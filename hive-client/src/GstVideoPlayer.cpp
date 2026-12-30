#include "GstVideoPlayer.h"

#include "AudioCommon.h"

#include <glibmm.h>

#include <cstdio>
#include <utility>

namespace hive {

namespace {
// GStreamer invokes need-data/seek-data on the appsrc streaming thread.
// Bind the reader to this source instance, never to a recycled GTK card.
struct Feed {
    std::shared_ptr<VideoSource> reader;
    int64_t cursor = 0;
};

gboolean seek_bytes(GstElement*, guint64 offset, Feed* feed) {
    if (offset > static_cast<guint64>(feed->reader->size())) return FALSE;
    feed->cursor = static_cast<int64_t>(offset);
    return TRUE;
}

void need_bytes(GstElement* src, guint length, Feed* feed) {
    auto& reader = *feed->reader;
    try {
        auto bytes = reader.read(feed->cursor, length == G_MAXUINT ? 65536 : length);
        if (reader.cancelled()) return;
        GstFlowReturn flow;
        if (bytes.empty()) {
            g_signal_emit_by_name(src, "end-of-stream", &flow);
            return;
        }
        auto* buf = gst_buffer_new_allocate(nullptr, bytes.size(), nullptr);
        gst_buffer_fill(buf, 0, bytes.data(), bytes.size());
        GST_BUFFER_OFFSET(buf) = feed->cursor;
        feed->cursor += bytes.size();
        GST_BUFFER_OFFSET_END(buf) = feed->cursor;
        g_signal_emit_by_name(src, "push-buffer", buf, &flow);
        gst_buffer_unref(buf);
    } catch (const std::exception&) {
        if (!reader.cancelled()) {
            GST_ELEMENT_ERROR(src, RESOURCE, READ, ("Video range unavailable"), (nullptr));
            GstFlowReturn flow;
            g_signal_emit_by_name(src, "end-of-stream", &flow);
        }
    }
}
} // namespace

GstVideoPlayer::GstVideoPlayer() {
    GError* init_error = nullptr;
    if (!gst_init_check(nullptr, nullptr, &init_error)) {
        last_error_ = init_error ? init_error->message : "GStreamer init failed";
        if (init_error) g_error_free(init_error);
        return;
    }

    playbin_ = gst_element_factory_make("playbin", "hive-video-playbin");
    sink_ = gst_element_factory_make("gtk4paintablesink", "hive-video-sink");
    if (!playbin_ || !sink_) {
        last_error_ = "playbin or gtk4paintablesink is unavailable";
        return;
    }

    // playbin takes a reference. Keep our own past pipeline teardown.
    gst_object_ref_sink(sink_);
    g_object_set(playbin_, "video-sink", sink_, nullptr);
    g_signal_connect(playbin_, "source-setup", G_CALLBACK(+[](
            GstElement*, GstElement* src, GstVideoPlayer* player) {
        if (!player->input_) return;
        auto* feed = new Feed{player->input_};
        g_object_set_data_full(G_OBJECT(src), "hive-video", feed,
            [](gpointer ptr) { delete static_cast<Feed*>(ptr); });
        // GstAppStreamType::RANDOM_ACCESS via the installed appsrc plugin.
        gst_util_set_object_arg(G_OBJECT(src), "stream-type", "random-access");
        g_object_set(src, "size", static_cast<gint64>(feed->reader->size()),
                     "format", GST_FORMAT_BYTES, nullptr);
        g_signal_connect(src, "seek-data", G_CALLBACK(seek_bytes), feed);
        g_signal_connect(src, "need-data", G_CALLBACK(need_bytes), feed);
    }), this);
    syncMasterVolume();
    GdkPaintable* raw_paintable = nullptr;
    g_object_get(sink_, "paintable", &raw_paintable, nullptr);
    if (!raw_paintable) {
        last_error_ = "gtk4paintablesink provided no paintable";
        return;
    }
    // g_object_get transferred one reference; Glib::wrap adopts it.
    paintable_ = Glib::wrap(raw_paintable, false);

    bus_ = gst_element_get_bus(playbin_);
    if (!bus_) {
        last_error_ = "playbin provided no message bus";
        return;
    }
    bus_watch_id_ = gst_bus_add_watch(bus_, &GstVideoPlayer::on_bus, this);
}

GstVideoPlayer::~GstVideoPlayer() {
    if (input_) input_->cancel();
    playing_ = false;
    if (bus_watch_id_ != 0) g_source_remove(bus_watch_id_);
    if (playbin_) gst_element_set_state(playbin_, GST_STATE_NULL);
    if (bus_) gst_object_unref(bus_);
    if (playbin_) gst_object_unref(playbin_);
    if (sink_) gst_object_unref(sink_);
    paintable_.reset();
}

void GstVideoPlayer::play(std::shared_ptr<VideoSource> input) {
    if (!available()) return;
    last_error_.clear();
    // Official playbin lifecycle: READY before replacing the URI. Keeping
    // the same playbin/sink (rather than constructing a new one) preserves
    // the GL context and prevents resource growth across track changes.
    stop();
    input_ = std::move(input);
    g_object_set(playbin_, "uri", "appsrc://", nullptr);
    playing_ = gst_element_set_state(playbin_, GST_STATE_PLAYING) !=
               GST_STATE_CHANGE_FAILURE;
}

void GstVideoPlayer::syncMasterVolume() {
    if (!playbin_) return;
    g_object_set(playbin_, "volume", static_cast<double>(hv::masterVolume()),
                 "mute", hv::masterMuted(), nullptr);
}

void GstVideoPlayer::toggle_pause() {
    if (!available()) return;
    playing_ = !playing_;
    gst_element_set_state(playbin_, playing_ ? GST_STATE_PLAYING
                                             : GST_STATE_PAUSED);
}

int64_t GstVideoPlayer::position_ms() const {
    gint64 pos = 0;
    if (!playbin_ || !gst_element_query_position(playbin_, GST_FORMAT_TIME, &pos)) return -1;
    return pos / GST_MSECOND;
}

void GstVideoPlayer::seek(int seconds) {
    gint64 duration = 0;
    const auto pos = position_ms();
    if (pos < 0 || !gst_element_query_duration(playbin_, GST_FORMAT_TIME, &duration) || duration <= 0)
        return;
    const auto target = std::clamp<gint64>((pos + seconds * 1000LL) * gint64(GST_MSECOND),
                                          0, duration - 1);
    gst_element_seek_simple(playbin_, GST_FORMAT_TIME,
        GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT), target);
}

void GstVideoPlayer::stop() {
    playing_ = false;
    if (input_) input_->cancel();
    if (playbin_) gst_element_set_state(playbin_, GST_STATE_READY);
    input_.reset();
}

gboolean GstVideoPlayer::on_bus(GstBus*, GstMessage* message, gpointer data) {
    auto& self = *static_cast<GstVideoPlayer*>(data);
    switch (GST_MESSAGE_TYPE(message)) {
    case GST_MESSAGE_EOS:
        self.playing_ = false;
        if (self.on_eos_) self.on_eos_();
        break;
    case GST_MESSAGE_ERROR: {
        GError* error = nullptr;
        gchar* debug = nullptr;
        gst_message_parse_error(message, &error, &debug);
        self.last_error_ = error ? error->message : "unknown video error";
        std::fprintf(stderr, "[hive-client] video: %s (%s)\n",
                     self.last_error_.c_str(), debug ? debug : "no debug");
        if (error) g_error_free(error);
        if (debug) g_free(debug);
        self.playing_ = false;
        if (self.on_error_) self.on_error_(self.last_error_);
        break;
    }
    default:
        break;
    }
    return G_SOURCE_CONTINUE;
}

} // namespace hive
