#include "HiveWindow.h"
#include "CliEditor.h"
#include "UsageBar.h"
#include "AttachmentUpload.h"
#include "AudioCommon.h"
#include "AudioPlayback.h"
#include "ChimpFlowClient.h"
#include "GlobalShortcuts.h"
#include "SpeechText.h"
#include "TtsEngine.h"
#include "VoiceView.h"
#include "MediaPlayer.h"
#include "text_utils.h"

#include <functional>

#include <thread>

#ifdef HIVEMIND_WITH_WEBKIT
#include <webkit/webkit.h>
#endif
#include <giomm/memoryinputstream.h>
#include <giomm/resource.h>
#include <gdkmm/pixbuf.h>
#include <algorithm>
#include <charconv>
#include <map>
#include <unordered_map>
#include <future>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

using nlohmann::json;

namespace hive {

using namespace text;   // factored pure helpers (unit-testable)

namespace {

const char* kCss = R"(
.hv-sidebar { background: @shade; }
.hv-sidebar list { background: transparent; }
.hv-sidebar row { border-radius: 8px; }
.hv-sidebar row:selected {
  background: alpha(@accent_color, 0.28);
  box-shadow: inset 3px 0 0 @accent_color;
}
.hv-msg-user   { background: alpha(@accent_color, 0.15); border-radius: 10px;
                 padding: 8px; margin: 4px 48px 4px 12px; }
.hv-msg-agent  { background: alpha(@window_fg_color, 0.07); border-radius: 10px;
                 padding: 8px; margin: 4px 12px 4px 48px; }
.hv-msg-agent button.hv-msg-speak {
  min-width: 0; min-height: 0; padding: 2px 7px; border-radius: 999px;
  opacity: 0.65; font-size: 0.85em;
}
.hv-msg-agent button.hv-msg-speak:hover { opacity: 1.0; }
.hv-msg-system { color: alpha(@window_fg_color, 0.6); font-style: italic;
                 margin: 4px 12px; }
.hv-msg-live   { opacity: 0.75; font-style: italic;
                 box-shadow: inset 0 0 0 1px alpha(@accent_color, 0.35); }
.hv-sender { font-weight: 600; font-size: 0.85em;
             color: alpha(@window_fg_color, 0.65); }
.hv-section { font-weight: 700; margin: 0; padding: 7px 10px;
  background: alpha(@window_fg_color, 0.06);
  border-bottom: 1px solid alpha(@window_fg_color, 0.08); }
.hv-time   { color: alpha(@window_fg_color, 0.45); font-size: 0.75em; }
.hv-dl     { padding: 2px 8px; min-height: 0; }
.hv-audio-card { background: alpha(@window_fg_color, 0.06);
  border: 1px solid alpha(@accent_color, 0.45); border-radius: 14px;
  padding: 10px 14px 10px 10px; margin: 4px 0; }
.hv-audio-play { border-radius: 50%; min-width: 48px; min-height: 48px;
  font-size: 1.3em; padding: 0;
  box-shadow: inset 0 0 0 2px @accent_color; }
.hv-code   { font-family: monospace; background: alpha(@window_fg_color, 0.08);
             border-radius: 8px; padding: 8px 10px; margin: 4px 0; }
.hv-tool   { color: alpha(@window_fg_color, 0.45); font-family: monospace;
             font-size: 0.8em; margin: 2px 12px; }
.hv-avatar { border-radius: 50%; min-width: 32px; min-height: 32px;
             font-weight: 700; color: white; margin: 6px 8px 0 4px; }
.hv-avatar-0 { background: #3584e4; }
.hv-avatar-1 { background: #33d17a; }
.hv-avatar-2 { background: #f6d32d; color: #3d3846; }
.hv-avatar-3 { background: #ff7800; }
.hv-avatar-4 { background: #9141ac; }
.hv-avatar-5 { background: #e01b24; }
.hv-avatar-user { background: @accent_color; }
.hv-name { font-weight: 700; font-size: 1.0em; }
.hv-name-0 { color: #3584e4; }
.hv-name-1 { color: #2ec27e; }
.hv-name-2 { color: #c19100; }
.hv-name-3 { color: #ff7800; }
.hv-name-4 { color: #9141ac; }
.hv-name-5 { color: #e01b24; }
.hv-name-user { color: @accent_color; }

/* Avatar picker grid (New Agent dialog) */
.avatar-pick { padding: 4px; border-radius: 10px; }
.avatar-pick:checked {
  background: alpha(@accent_color, 0.18);
  box-shadow: 0 0 0 2px @accent_color;
}
.avatar-pick-auto { padding: 8px 10px; font-size: 12px; opacity: 0.8; }

/* Settings dialog: section sidebar + content stack */
.hv-settings-sidebar { background: alpha(@window_fg_color, 0.04);
  min-width: 150px; }
.hv-settings-sidebar row { padding: 10px 14px; }
.hv-settings-sidebar row:selected { background: alpha(@accent_color, 0.18); }
.hv-settings-page { margin: 16px; }
.hv-font-scale { min-width: 220px; }

/* Context menus (right-click roster/threads) */
.hv-menu-item { padding: 6px 12px; min-width: 140px; }
.hv-menu-item label { margin: 0; }
.hv-prompt-frame { border: 1px solid alpha(@window_fg_color, 0.2);
                   border-radius: 8px; }
.hv-prompt-frame textview { padding: 6px; }
.error { color: @error_color; }
.hv-video-play { background: #d93025; color: white; border-radius: 32px;
                 min-width: 64px; min-height: 64px; padding: 0; font-size: 28px; }
.hv-video-play:hover { background: #b3261e; }
.hv-unread-dot { color: @accent_color; font-weight: bold; }
.hv-group-header { font-weight: bold; }
.hv-group-meta { opacity: 0.65; font-size: 0.9em; }
.hv-state-tag { font-size: 10px; padding: 1px 8px; border-radius: 8px;
                background: alpha(@accent_color, 0.15); color: @accent_color; }
.hv-state-ready { font-size: 10px; padding: 1px 8px; border-radius: 8px;
  background: alpha(@success_color, 0.18); color: @success_color; }
.hv-state-down { font-size: 10px; padding: 1px 8px; border-radius: 8px;
  background: alpha(@window_fg_color, 0.08); color: alpha(@window_fg_color, 0.5); }
/* Worker group headers in the roster (chevron + name + online pill) */
.hv-worker-header { font-weight: 600; font-size: 0.85em;
  color: alpha(@window_fg_color, 0.75); }
.hv-worker-chevron { color: alpha(@window_fg_color, 0.5);
  font-size: 0.8em; min-width: 14px; }
.hv-worker-offline { opacity: 0.55; }
/* Agents homed on an offline worker — visible but clearly inert */
.hv-offline { opacity: 0.45; }
)";



// ── chat message rendering ──────────────────────────────────────────────────
// Agent message bodies arrive as hive-brain turn transcripts: natural language
// interleaved with "[tool: name args…]" call lines and "  → {json}" result
// lines. Strip the transcript plumbing for display; the raw body can still be
// dumped to a debug log (HIVEMIND_DEBUG=1 → ~/.local/share/hivemind/client-raw.log).



// ── GResource SVG icons ───────────────────────────────────────────────────
// Icons ship as currentColor-stroked SVGs bundled into the binary. GTK's
// pixbuf loader doesn't resolve currentColor from CSS, so we substitute the
// theme foreground explicitly — this is what makes icons follow dark/light
// mode. Avatars carry their own identity colors and load verbatim.
extern "C" { GResource* hivemind_get_resource(void); }

static std::string resource_text(const std::string& path) {
    // C API with nullptr GError: returns NULL on a missing resource and
    // NEVER throws. glibmm's lookup_data_global RAISES Glib::Error on a
    // miss — and a throw inside a GTK signal handler kills the callback
    // (2026-09-14: a stale stored avatar name aborted the roster rebuild
    // mid-render and left the Agents list EMPTY).
    GBytes* bytes = g_resources_lookup_data(
        path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!bytes) return {};
    gsize sz = 0;
    const auto* data = static_cast<const char*>(g_bytes_get_data(bytes, &sz));
    std::string out{data, sz};
    g_bytes_unref(bytes);
    return out;
}

static Glib::RefPtr<Gdk::Pixbuf> svg_pixbuf(std::string svg, int size) {
    // A corrupt/missing avatar must NEVER crash the app: render a
    // transparent square when the input is empty or unparseable.
    static const char* kBlank =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 1 1'/>";
    if (svg.empty()) svg = kBlank;
    auto stream = Gio::MemoryInputStream::create();
    stream->add_bytes(Glib::Bytes::create(svg.data(), svg.size()));
    try {
        return Gdk::Pixbuf::create_from_stream_at_scale(stream, size, size,
                                                        true);
    } catch (const Glib::Error&) {
        auto retry = Gio::MemoryInputStream::create();
        retry->add_bytes(Glib::Bytes::create(kBlank, strlen(kBlank)));
        try {
            return Gdk::Pixbuf::create_from_stream_at_scale(retry, size,
                                                            size, true);
        } catch (...) {
            return Glib::RefPtr<Gdk::Pixbuf>();   // image clears; no crash
        }
    }
}

static Glib::RefPtr<Gdk::Pixbuf> themed_icon_pixbuf(const std::string& name,
                                                    int size, bool dark) {
    std::string svg = resource_text("/com/hivemind/client/icons/" + name + ".svg");
    const std::string fg = dark ? "#eeeeec" : "#241f31";
    std::string::size_type pos = 0;
    while ((pos = svg.find("currentColor", pos)) != std::string::npos) {
        svg.replace(pos, 12, fg);
    }
    return svg_pixbuf(svg, size);
}

static Glib::RefPtr<Gdk::Pixbuf> avatar_pixbuf(const std::string& name, int size) {
    return svg_pixbuf(resource_text("/com/hivemind/client/avatars/" + name + ".svg"),
                      size);
}


// Hive-garden avatar set (data/avatars): 20 cartoon creatures on hexagon
// badges — five bees first (they are the HiveMind brand), then the garden
// friends. Ordered so picker grids open with the bees.
const std::vector<std::string>& avatar_names() {
    static const std::vector<std::string> names = {
        "queen-bee", "worker-bee", "drone-bee", "honey-bee", "bumblebee",
        "ladybug", "butterfly", "blue-butterfly", "dragonfly", "firefly",
        "caterpillar", "snail", "ant", "beetle", "spider",
        "moth", "grasshopper", "worm", "mantis", "cricket",
    };
    return names;
}

// "Auto" avatar choice: stable hash of the agent name into the dept set, so
// an uncustomized agent keeps the same face across roster and bubbles.
const std::string& auto_avatar(const std::string& name) {
    return avatar_names()[std::hash<std::string>{}(name) % avatar_names().size()];
}

// Department-head avatar from the bundled SVG set. auto_avatar keeps an
// agent's face consistent across the roster and every bubble; the user gets
// the person-silhouette hex.
//
// HiDPI (Wayland/4K): GTK works in logical pixels and the compositor scales;
// for raster content to stay crisp the pixbuf must carry scale × logical
// pixels. Our avatars are SVG, so supersampling is free — render at 2× the
// logical size and let Gtk::Image downscale to the logical allocation. On a
// 2× surface the full data is used (crisp); on 1× it just looks smoother.
constexpr int AVATAR_LOGICAL = 64;    // bubble avatar edge, logical px
constexpr int AVATAR_SUPERSAMPLE = 2; // HiDPI oversampling factor

Gtk::Widget* make_avatar(const std::string& name, bool is_user,
                         int logical = AVATAR_LOGICAL,
                         const std::string& avatar = "") {
    // Chosen avatar wins; "" = user silhouette for the human, stable
    // name-hash into the set for agents. Fallback chain for STALE choices
    // (stored avatar names from a replaced set, e.g. old department heads
    // after the hive-garden redesign): missing resource -> auto hash ->
    // user silhouette. Never render nothing — and never crash.
    std::string res = avatar.empty()
        ? (is_user ? "user" : auto_avatar(name))
        : avatar;
    if (resource_text("/com/hivemind/client/avatars/" + res + ".svg").empty())
        res = is_user ? "user" : auto_avatar(name);
    if (resource_text("/com/hivemind/client/avatars/" + res + ".svg").empty())
        res = "user";
    auto* img = Gtk::make_managed<Gtk::Image>();
    img->set(avatar_pixbuf(res, logical * AVATAR_SUPERSAMPLE));
    img->set_pixel_size(logical);
    img->set_valign(Gtk::Align::START);
    return img;
}

hv::AgentInfo voice_agent_info(const json& a) {
    hv::AgentInfo info;
    info.id = a.value("id", "");
    info.name = a.value("name", "");
    info.role = a.value("role", "");
    info.avatar = a.value("avatar", "");
    info.state = a.value("state", "");
    info.worker = a.value("worker", "");
    info.busy = a.value("busy", false);
    info.online = a.value("online", info.state != "offline");
    return info;
}

std::vector<hv::AgentInfo> voice_agent_infos(const json& agents) {
    std::vector<hv::AgentInfo> out;
    if (!agents.is_array()) return out;
    out.reserve(agents.size());
    for (const auto& a : agents) out.push_back(voice_agent_info(a));
    return out;
}

} // namespace

// Install a HeaderBar as a dialog's titlebar (CSD) so the compositor doesn't
// draw a second server-side title bar above it — same fix as the main
// window's set_titlebar(). Close button only, matching GNOME dialog style.
void set_accessible_label(Gtk::Widget& widget, const Glib::ustring& label) {
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget.gobj()),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   label.c_str(), -1);
}

void set_accessible_button_label(Gtk::Button& button,
                                 const Glib::ustring& label) {
    set_accessible_label(button, label);
    // GtkButton derives its accessible name from a textual child before the
    // button's own LABEL property. Name that child as well for emoji-only
    // buttons; image-only header buttons already use the parent property.
    if (auto* child = button.get_child()) set_accessible_label(*child, label);
}

static void install_dialog_titlebar(Gtk::Dialog& dialog,
                                    const std::string& title) {
    auto* hb = Gtk::make_managed<Gtk::HeaderBar>();
    hb->set_decoration_layout(":close");   // dialogs: no min/max
    hb->set_show_title_buttons(true);
    auto* label = Gtk::make_managed<Gtk::Label>(title);
    label->add_css_class("title");
    hb->set_title_widget(*label);
    dialog.set_titlebar(*hb);
}

void HiveWindow::setup_icons() {
    // Build the persistent widget structure exactly once. Retinting on theme
    // change only swaps pixbufs into these same Gtk::Image widgets.
    auto slot = [this](Gtk::Button& btn, const std::string& icon,
                       const std::string& tip) {
        auto* img = Gtk::make_managed<Gtk::Image>();
        img->set(themed_icon_pixbuf(icon, 16, dark_mode_));
        btn.set_child(*img);
        btn.set_tooltip_text(tip);
        set_accessible_label(btn, tip);
        icon_slots_.push_back({&btn, img, icon});
    };
    slot(new_agent_btn_,     "agent-add",  "Create a new agent");
    slot(new_thread_btn_,    "thread-add", "Start a new thread");
    slot(tasks_btn_,         "task-add",   "Schedule a task (routine)");
    slot(connect_btn_,       "connect",    "Connect to a hive-server");
    slot(volume_btn_,        "volume",     "Master volume");
    slot(settings_btn_,      "settings",   "Settings — your display name & avatar");
    slot(send_btn_,          "send",       "Send message");

    sync_master_volume_ui();
}

void HiveWindow::sync_master_volume_ui() {
    // Gain only. Never stop/clear/pause playback or cancel an agent turn.
    hv::setMasterVolume(
        static_cast<float>(volume_scale_.get_value() / 100.0));
    hv::setMasterMuted(volume_mute_.get_active());
    if (app_settings_)
        app_settings_->set_double("master-volume", hv::masterVolume());
    if (active_video_media_) active_video_media_->syncMasterVolume();

    const bool silent = hv::masterMuted() || hv::masterVolume() <= 0.0f;
    const std::string icon = silent ? "volume-muted" : "volume";
    for (auto& slot : icon_slots_) {
        if (slot.btn != &volume_btn_) continue;
        slot.icon = icon;
        slot.img->set(themed_icon_pixbuf(icon, 16, dark_mode_));
    }
    const auto percent = static_cast<int>(std::lround(hv::masterVolume() * 100));
    const std::string state = hv::masterMuted()
        ? "muted"
        : std::to_string(percent) + "%";
    volume_btn_.set_tooltip_text("Master volume — " + state);
    set_accessible_label(volume_btn_, "Master volume, " + state);
}

void HiveWindow::refresh_themed_icons() {
    for (auto& s : icon_slots_)
        s.img->set(themed_icon_pixbuf(s.icon, 16, dark_mode_));
}

nlohmann::json HiveWindow::ui_open_dialog(const std::string& name) {
    return invoke_on_ui([this, name] {
        if (name == "new-thread")      on_new_thread();
        else if (name == "new-agent")  on_new_agent();
        else if (name == "settings")   on_settings();
        else if (name == "volume")     volume_btn_.activate();
        else if (name == "tasks")      on_new_task();
        else return json{{"error", "unknown dialog"}};
        return json{{"opened", name}};
    });
}

// Phase 37: the client runs on the HOST desktop now (not in a podman
// container), so the in-app Dark/Light switch is gone — appearance
// follows GNOME's system style. Ubuntu drives dark via TWO keys, so
// read BOTH: color-scheme == 'prefer-dark' (GNOME standard) OR
// gtk-theme ending in '-dark' (Ubuntu's Appearance panel flips
// 'Yaru' ↔ 'Yaru-dark' and leaves color-scheme at 'default').
// Non-GNOME desktops without the schema keep GTK's default.
void HiveWindow::follow_system_theme() {
    auto src = Gio::SettingsSchemaSource::get_default();
    const std::string kA11ySchema = "org.gnome.desktop.a11y.interface";
    if (src && src->lookup(kA11ySchema, true)) {
        a11y_settings_ = Gio::Settings::create(kA11ySchema);
        auto apply_contrast = [this] {
            const bool enabled = a11y_settings_->get_boolean("high-contrast");
            if (enabled == high_contrast_) return;
            high_contrast_ = enabled;
            apply_theme();
        };
        a11y_settings_->signal_changed("high-contrast")
            .connect([apply_contrast](const Glib::ustring&) {
                apply_contrast();
            });
        high_contrast_ = a11y_settings_->get_boolean("high-contrast");
    }
    const std::string kIfaceSchema = "org.gnome.desktop.interface";
    if (!src || !src->lookup(kIfaceSchema, true)) return;
    iface_settings_ = Gio::Settings::create(kIfaceSchema);
    auto apply_from_gnome = [this] {
        const bool cs_dark =
            iface_settings_->get_string("color-scheme") == "prefer-dark";
        std::string gt = iface_settings_->get_string("gtk-theme");
        for (auto& c : gt) c = (char)std::tolower((unsigned char)c);
        const bool theme_dark =
            gt.size() > 5 && gt.compare(gt.size() - 5, 5, "-dark") == 0;
        const bool dark = cs_dark || theme_dark;
        if (dark != dark_mode_) {
            dark_mode_ = dark;
            apply_theme();
        }
    };
    iface_settings_->signal_changed("color-scheme")
        .connect([this, apply_from_gnome](const Glib::ustring&) {
            apply_from_gnome();
        });
    iface_settings_->signal_changed("gtk-theme")
        .connect([this, apply_from_gnome](const Glib::ustring&) {
            apply_from_gnome();
        });
    apply_from_gnome();   // initial state
}

void HiveWindow::apply_theme() {
    auto settings = Gtk::Settings::get_default();
#if GTK_CHECK_VERSION(4, 20, 0)
    // GTK 4.20 replaced gtk-application-prefer-dark-theme with an explicit
    // interface color scheme. The old property is deprecated and no longer
    // drives Adwaita's CSS on current GNOME/GTK4 desktops.
    // Ubuntu's Yaru/Yaru-dark settings are GTK3 themes; this installation
    // has no Yaru gtk-4.0/gtk.css. Leaving GTK4 pointed at Yaru-dark makes
    // theme import fail and loses the normal window styling entirely.
    settings->property_gtk_theme_name().set_value("Adwaita");
    // GtkSettings is process-local: this selects Adwaita's variant for the
    // application without writing the user's desktop preference. The
    // provider properties independently govern our own CSS media queries.
    settings->property_gtk_interface_color_scheme().set_value(
        dark_mode_ ? Gtk::InterfaceColorScheme::DARK
                   : Gtk::InterfaceColorScheme::LIGHT);
    settings->property_gtk_interface_contrast().set_value(
        high_contrast_ ? Gtk::InterfaceContrast::MORE
                       : Gtk::InterfaceContrast::NO_PREFERENCE);
    g_object_set(appearance_css_->gobj(),
                 "prefers-color-scheme",
                 dark_mode_ ? GTK_INTERFACE_COLOR_SCHEME_DARK
                            : GTK_INTERFACE_COLOR_SCHEME_LIGHT,
                 "prefers-contrast",
                 high_contrast_ ? GTK_INTERFACE_CONTRAST_MORE
                                : GTK_INTERFACE_CONTRAST_NO_PREFERENCE,
                 nullptr);
#else
    settings->property_gtk_application_prefer_dark_theme()
        .set_value(dark_mode_);
    // Legacy Yaru GTK3 installations expose dark as a separate theme name.
    std::string theme = settings->property_gtk_theme_name().get_value();
    const bool has_dark_suffix =
        theme.size() > 5 && theme.compare(theme.size() - 5, 5, "-dark") == 0;
    if (!dark_mode_ && has_dark_suffix) {
        theme.resize(theme.size() - 5);
        settings->property_gtk_theme_name().set_value(theme);
    } else if (dark_mode_ && !has_dark_suffix && theme == "Yaru") {
        settings->property_gtk_theme_name().set_value("Yaru-dark");
    }
#endif
    refresh_themed_icons();
}

// Font scale slider → gtk-xft-dpi (1/1024 pt units). 1.0 maps to -1 =
// "follow the system", so the default always respects the desktop's own
// DPI/scaling; other values override it app-locally.
// GTK4 gotcha: the adjustment "changed" signal fires DURING the viewport's
// size-allocation pass. Setting value synchronously there updates the
// scrollbar but leaves the viewport's child allocation stale (chat looks
// frozen at the old position until the user scrolls). Deferring to idle —
// after the frame's layout completes — makes the viewport actually move.
void HiveWindow::scroll_chat_to_bottom() {
    if (chat_scroll_idle_) return;   // coalesce bursts of "changed" signals
    chat_scroll_idle_ = true;
    Glib::signal_idle().connect_once([this] {
        chat_scroll_idle_ = false;
        if (!chat_stick_bottom_) return;
        auto a = chat_scroll_.get_vadjustment();
        chat_scroll_prog_ = true;   // don't let our own scroll flip the sticky flag
        a->set_value(a->get_upper() - a->get_page_size());
        Glib::signal_idle().connect_once([this] { chat_scroll_prog_ = false; });
    });
}

void HiveWindow::apply_font_scale() {
    const int dpi = font_scale_ == 1.0
        ? -1 : (int)std::lround(96.0 * 1024 * font_scale_);
    Gtk::Settings::get_default()->property_gtk_xft_dpi().set_value(dpi);
}

// Settings — classic two-pane dialog: section sidebar on the left
// (Interface / User / ChimpFlow), settings stack on the right. Interface
// switches apply live; User identity and the ChimpFlow connection save with
// the Save button. Per-agent voice choices save immediately and preview.
void HiveWindow::on_settings() {
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title("Settings");
    install_dialog_titlebar(*dialog, "Settings");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->set_default_size(620, 480);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    dialog->add_button("Save", Gtk::ResponseType::OK);
    dialog->set_default_response(Gtk::ResponseType::OK);

    auto* body = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL);
    auto* sidebar = Gtk::make_managed<Gtk::ListBox>();
    sidebar->add_css_class("hv-settings-sidebar");
    auto* stack = Gtk::make_managed<Gtk::Stack>();
    stack->set_hexpand(true);
    stack->set_vexpand(true);
    stack->set_transition_type(Gtk::StackTransitionType::CROSSFADE);
    auto* sep = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL);
    body->append(*sidebar);
    body->append(*sep);
    body->append(*stack);

    auto add_section = [&](const char* id, const char* label) {
        auto* l = Gtk::make_managed<Gtk::Label>(label);
        l->set_halign(Gtk::Align::START);
        auto* row = Gtk::make_managed<Gtk::ListBoxRow>();
        row->set_child(*l);
        row->set_data("page", (void*)id);
        sidebar->append(*row);
    };
    add_section("interface", "🖥  Interface");
    add_section("user", "👤  User");
    add_section("chimpflow", "🔊  ChimpFlow");
    sidebar->signal_row_selected().connect([stack](Gtk::ListBoxRow* row) {
        if (row) stack->set_visible_child(
            (const char*)row->get_data("page"));
    });

    // ── Interface page ──────────────────────────────────────────────────
    auto* iface = Gtk::make_managed<Gtk::Grid>();
    iface->add_css_class("hv-settings-page");
    iface->set_row_spacing(14);
    iface->set_column_spacing(12);

    // Phase 37: no in-app theme switch — the app follows the GNOME
    // system style (Settings → Appearance). Note only.
    auto* dark_lbl = Gtk::make_managed<Gtk::Label>("Appearance");
    dark_lbl->set_halign(Gtk::Align::END);
    auto* dark_note = Gtk::make_managed<Gtk::Label>(
        "Follows the GNOME system style (Settings → Appearance)");
    dark_note->set_halign(Gtk::Align::START);
    dark_note->add_css_class("hv-time");
    iface->attach(*dark_lbl, 0, 0);
    iface->attach(*dark_note, 1, 0);

    auto* fs_lbl = Gtk::make_managed<Gtk::Label>("Font scale");
    fs_lbl->set_halign(Gtk::Align::END);
    auto* fs = Gtk::make_managed<Gtk::Scale>(Gtk::Orientation::HORIZONTAL);
    fs->add_css_class("hv-font-scale");
    fs->set_range(0.75, 1.75);
    fs->set_increments(0.05, 0.25);
    fs->add_mark(1.0, Gtk::PositionType::BOTTOM, "100%");
    fs->set_value(font_scale_);
    fs->set_tooltip_text("1.00 follows the system DPI/scaling");
    fs->signal_value_changed().connect([this, fs] {
        font_scale_ = fs->get_value();
        apply_font_scale();
        save_config();
    });
    iface->attach(*fs_lbl, 0, 1);
    iface->attach(*fs, 1, 1);

    auto* srv_lbl = Gtk::make_managed<Gtk::Label>("Server");
    srv_lbl->set_halign(Gtk::Align::END);
    auto* srv = Gtk::make_managed<Gtk::Label>(server_url_);
    srv->set_halign(Gtk::Align::START);
    srv->add_css_class("dim-label");
    iface->attach(*srv_lbl, 0, 2);
    iface->attach(*srv, 1, 2);
    stack->add(*iface, "interface");

    // ── User page ───────────────────────────────────────────────────────
    auto* user = Gtk::make_managed<Gtk::Grid>();
    user->add_css_class("hv-settings-page");
    user->set_row_spacing(14);
    user->set_column_spacing(12);

    auto* name = Gtk::make_managed<Gtk::Entry>();
    name->set_placeholder_text("You");
    name->set_text(display_name_);

    // Avatar picker: default user silhouette tile, then the 20 dept heads.
    auto* avatar_grid = Gtk::make_managed<Gtk::Grid>();
    avatar_grid->set_column_spacing(6);
    avatar_grid->set_row_spacing(6);
    auto* chosen = new std::string(user_avatar_);          // freed in response lambda
    auto* tiles = new std::vector<
        std::pair<std::string, Gtk::ToggleButton*>>();     // freed likewise
    Gtk::ToggleButton* leader = nullptr;
    auto add_tile = [&](const std::string& val, Gtk::Widget* content,
                        const std::string& tip, int col, int row) {
        auto* b = Gtk::make_managed<Gtk::ToggleButton>();
        b->set_child(*content);
        b->add_css_class("avatar-pick");
        b->set_tooltip_text(tip);
        set_accessible_label(*b, tip);
        tiles->push_back({val, b});
        if (!leader) { leader = b; if (chosen->empty()) b->set_active(true); }
        else { b->set_group(*leader); if (val == *chosen) b->set_active(true); }
        b->signal_toggled().connect([b, chosen, val] {
            if (b->get_active()) *chosen = val;
        });
        avatar_grid->attach(*b, col, row);
    };
    {
        auto* img = Gtk::make_managed<Gtk::Image>();
        img->set(avatar_pixbuf("user", 64));
        img->set_pixel_size(32);
        add_tile("", img, "Default user avatar", 0, 0);
    }
    const auto& avatars = avatar_names();
    for (size_t i = 0; i < avatars.size(); ++i) {
        auto* img = Gtk::make_managed<Gtk::Image>();
        img->set(avatar_pixbuf(avatars[i], 64));
        img->set_pixel_size(32);
        add_tile(avatars[i], img, avatars[i], (int)((i + 1) % 5), (int)((i + 1) / 5));
    }

    auto* name_lbl = Gtk::make_managed<Gtk::Label>("Display name");
    name_lbl->set_halign(Gtk::Align::END);
    user->attach(*name_lbl, 0, 0);
    name->set_hexpand(true);
    user->attach(*name, 1, 0);
    auto* av_lbl = Gtk::make_managed<Gtk::Label>("Avatar");
    av_lbl->set_halign(Gtk::Align::END);
    av_lbl->set_valign(Gtk::Align::START);
    user->attach(*av_lbl, 0, 1);
    user->attach(*avatar_grid, 1, 1);
    stack->add(*user, "user");

    // ── ChimpFlow page ──────────────────────────────────────────────────
    // Connection fields share the dialog's existing Save button. Voice
    // assignments are independent: selecting one saves it immediately and
    // synthesizes a short greeting off the GTK thread.
    auto* voice_page =
        Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 12);
    voice_page->add_css_class("hv-settings-page");

    auto* connection_grid = Gtk::make_managed<Gtk::Grid>();
    connection_grid->set_row_spacing(10);
    connection_grid->set_column_spacing(12);
    const auto endpoint =
        voice_settings::parseEndpoint(voice_prefs_.chimpflowUrl());
    auto* address = Gtk::make_managed<Gtk::Entry>();
    address->set_text(endpoint.address);
    address->set_placeholder_text("127.0.0.1");
    address->set_hexpand(true);
    address->set_input_purpose(Gtk::InputPurpose::URL);
    set_accessible_label(*address, "ChimpFlow address");
    auto* port = Gtk::make_managed<Gtk::Entry>();
    port->set_text(endpoint.port);
    port->set_placeholder_text("8090");
    port->set_max_width_chars(8);
    port->set_input_purpose(Gtk::InputPurpose::DIGITS);
    set_accessible_label(*port, "ChimpFlow port");
    auto* chimp_key = Gtk::make_managed<Gtk::PasswordEntry>();
    chimp_key->set_text(voice_prefs_.chimpflowKey());
    chimp_key->set_show_peek_icon(true);
    chimp_key->set_hexpand(true);
    set_accessible_label(*chimp_key, "ChimpFlow API key");
    auto add_connection_row = [connection_grid](const char* text,
                                                Gtk::Widget& field, int row) {
        auto* label = Gtk::make_managed<Gtk::Label>(text);
        label->set_halign(Gtk::Align::END);
        connection_grid->attach(*label, 0, row);
        connection_grid->attach(field, 1, row);
    };
    add_connection_row("Address", *address, 0);
    add_connection_row("Port", *port, 1);
    add_connection_row("API key", *chimp_key, 2);
    auto* model_dropdown = Gtk::make_managed<Gtk::DropDown>(
        Gtk::StringList::create(
            std::vector<Glib::ustring>{"Gateway default (kokoro-82m)"}));
    model_dropdown->set_sensitive(false);
    set_accessible_label(*model_dropdown, "ChimpFlow TTS model");
    add_connection_row("TTS model", *model_dropdown, 3);
    voice_page->append(*connection_grid);

    auto* connection_error = Gtk::make_managed<Gtk::Label>();
    connection_error->set_wrap(true);
    connection_error->set_xalign(0.0f);
    connection_error->set_halign(Gtk::Align::START);
    connection_error->add_css_class("error");
    voice_page->append(*connection_error);

    auto* voice_intro = Gtk::make_managed<Gtk::Label>(
        "Agent voices save automatically. Selecting a voice plays a short preview.");
    voice_intro->set_wrap(true);
    voice_intro->set_xalign(0.0f);
    voice_intro->set_halign(Gtk::Align::START);
    voice_page->append(*voice_intro);
    auto* voice_status = Gtk::make_managed<Gtk::Label>("Checking ChimpFlow…");
    voice_status->set_wrap(true);
    voice_status->set_xalign(0.0f);
    voice_status->set_halign(Gtk::Align::START);
    voice_status->add_css_class("dim-label");
    voice_page->append(*voice_status);

    auto* voice_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    voice_scroll->set_policy(Gtk::PolicyType::NEVER,
                             Gtk::PolicyType::AUTOMATIC);
    voice_scroll->set_vexpand(true);
    auto* voice_list = Gtk::make_managed<Gtk::ListBox>();
    voice_list->set_selection_mode(Gtk::SelectionMode::NONE);
    voice_list->add_css_class("boxed-list");
    voice_scroll->set_child(*voice_list);
    voice_page->append(*voice_scroll);
    stack->add(*voice_page, "chimpflow");

    // Reconnect tests whatever is currently typed in the Address/Port/Key
    // fields — no need to Save first — and reloads models and voices.
    auto* reconnect = Gtk::make_managed<Gtk::Button>("Reconnect");
    reconnect->set_tooltip_text(
        "Test the address, port, and key above and reload models and "
        "voices without saving");
    reconnect->set_halign(Gtk::Align::START);
    voice_page->append(*reconnect);

    auto weak_dialog = std::make_shared<Gtk::Dialog*>(dialog);
    dialog->signal_destroy().connect(
        [weak_dialog] { *weak_dialog = nullptr; });
    const auto settings_agents = agents_;
    const auto chimpflow_url = voice_prefs_.chimpflowUrl();
    const auto chimpflow_api_key = voice_prefs_.chimpflowKey();

    // Model picker state. model_ids[i] is the model id each dropdown
    // index maps to ("" = gateway default); updating_dropdown guards
    // against our own programmatic set_selected() during rebuilds.
    auto model_ids = std::make_shared<std::vector<std::string>>();
    auto active_model =
        std::make_shared<std::string>(voice_prefs_.ttsModel());
    auto updating_dropdown = std::make_shared<bool>(false);

    // Rebuilds the model dropdown and per-agent voice rows from one
    // fetch. Declared before refetch so the two can capture each other.
    // SHARED, not by-reference: the async fetch completes after
    // on_settings returns, so a stack std::function captured with &rebuild
    // is dangling when the done-queue closure runs — that was the
    // open-Settings crash.
    auto rebuild = std::make_shared<std::function<void(
        std::vector<std::string>, std::vector<std::string>, std::string,
        std::string)>>();

    std::function<void(std::string url, std::string key, std::string model)>
        refetch = [this, weak_dialog, voice_status, voice_list,
                   settings_agents, model_dropdown, model_ids,
                   updating_dropdown, rebuild](std::string url,
                                               std::string key,
                                               std::string model) {
            run_async([this, async = async_, weak_dialog, voice_status,
                       voice_list, settings_agents, model_dropdown, model_ids,
                       updating_dropdown, rebuild, url, key, model] {
                std::vector<std::string> models;
                std::vector<std::string> voices;
                std::string error;
                try {
                    hv::ChimpFlowClient chimpflow{url, key};
                    if (key.empty())
                        error = "Enter the ChimpFlow API key, then click "
                                "Reconnect or Save.";
                    else if (!chimpflow.healthy())
                        error = "ChimpFlow is offline. Check the address and "
                                "port, then click Reconnect.";
                    else {
                        models = chimpflow.models();
                        // Voice ids are model-scoped. "" (gateway default)
                        // lists the default model's speakers (kokoro-82m).
                        const std::string effective =
                            model.empty() ? "kokoro-82m" : model;
                        voices = chimpflow.voicesForModel(effective);
                        if (voices.empty())
                            error = "Model \"" + effective +
                                    "\" returned no voices.";
                    }
                } catch (const std::exception& e) {
                    error = std::string{
                                "Could not load ChimpFlow settings: "} +
                            e.what();
                }
                std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back(
                    [weak_dialog, rebuild, model_dropdown, model_ids,
                     updating_dropdown, voice_status, voice_list,
                     settings_agents, models = std::move(models),
                     voices = std::move(voices), error = std::move(error),
                     model] {
                        if (!*weak_dialog) return;
                        (*rebuild)(std::move(models), std::move(voices),
                                   std::move(error), model);
                    });
                async->dispatcher.emit();
            });
        };

    *rebuild = [this, weak_dialog, voice_status, voice_list,
                settings_agents, model_dropdown, model_ids,
                updating_dropdown](
                  std::vector<std::string> models,
                  std::vector<std::string> voices, std::string error,
                  std::string selected_model) {
        if (!alive_ || !*weak_dialog) return;

        // Model dropdown: gateway default first, then served models,
        // then a "(saved)" entry if the persisted model is unavailable.
        *updating_dropdown = true;
        model_ids->clear();
        std::vector<Glib::ustring> labels;
        model_ids->push_back("");
        labels.push_back("Gateway default (kokoro-82m)");
        for (const auto& m : models) {
            model_ids->push_back(m);
            labels.push_back(m);
        }
        if (!selected_model.empty() &&
            std::find(model_ids->begin(), model_ids->end(),
                      selected_model) == model_ids->end()) {
            model_ids->push_back(selected_model);
            labels.push_back(selected_model + " (saved)");
        }
        model_dropdown->set_model(Gtk::StringList::create(labels));
        const auto found =
            std::find(model_ids->begin(), model_ids->end(), selected_model);
        if (found != model_ids->end())
            model_dropdown->set_selected(static_cast<guint>(
                std::distance(model_ids->begin(), found)));
        model_dropdown->set_sensitive(error.empty());
        *updating_dropdown = false;

        // The voice catalog is scoped to the selected model; rebuild the
        // per-agent rows from this fetch.
        while (auto* c = voice_list->get_first_child())
            voice_list->remove(*c);
        voice_status->set_text(
            error.empty()
                ? std::to_string(voices.size()) + " voices available for \"" +
                      (selected_model.empty() ? std::string{"kokoro-82m"}
                                              : selected_model) +
                      "\""
                : error);
        if (!error.empty()) return;
        if (settings_agents.empty()) {
            auto* empty =
                Gtk::make_managed<Gtk::Label>("No agents available");
            empty->set_margin(16);
            empty->set_halign(Gtk::Align::START);
            empty->add_css_class("dim-label");
            voice_list->append(*empty);
            return;
        }
        for (const auto& agent : settings_agents) {
            const std::string id = agent.value("id", "");
            const std::string agent_name = agent.value("name", "?");
            if (id.empty()) continue;
            const std::string current = voice_prefs_.voiceFor(id);
            auto voice_ids =
                std::make_shared<std::vector<std::string>>();
            std::vector<Glib::ustring> labels;
            voice_ids->push_back("");
            labels.push_back("Default voice");
            for (const auto& voice : voices) {
                voice_ids->push_back(voice);
                labels.push_back(voice);
            }
            if (!current.empty() &&
                std::find(voice_ids->begin(), voice_ids->end(),
                          current) == voice_ids->end()) {
                voice_ids->push_back(current);
                labels.push_back(current + " (saved)");
            }

            auto* row = Gtk::make_managed<Gtk::ListBoxRow>();
            auto* box = Gtk::make_managed<Gtk::Box>(
                Gtk::Orientation::HORIZONTAL, 12);
            box->set_margin(8);
            auto* agent_label =
                Gtk::make_managed<Gtk::Label>(agent_name);
            agent_label->set_halign(Gtk::Align::START);
            agent_label->set_hexpand(true);
            agent_label->set_ellipsize(Pango::EllipsizeMode::END);
            auto* dropdown = Gtk::make_managed<Gtk::DropDown>(
                Gtk::StringList::create(labels));
            dropdown->set_valign(Gtk::Align::CENTER);
            dropdown->set_sensitive(error.empty());
            set_accessible_label(*dropdown,
                                 "Voice for " + agent_name);
            // GtkDropDown otherwise announces only its current
            // value ("Default voice"), leaving six identical
            // controls to a screen reader. The visible agent
            // label is the accessible name; the voice remains
            // the control's selected value.
            gtk_accessible_update_relation(
                GTK_ACCESSIBLE(dropdown->gobj()),
                GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                agent_label->gobj(), nullptr, -1);
            const auto found = std::find(
                voice_ids->begin(), voice_ids->end(), current);
            if (found != voice_ids->end())
                dropdown->set_selected(static_cast<guint>(
                    std::distance(voice_ids->begin(), found)));
            box->append(*agent_label);
            box->append(*dropdown);
            row->set_child(*box);
            voice_list->append(*row);

            // Connect AFTER selecting the persisted value so
            // opening Settings never saves or speaks a preview.
            dropdown->property_selected().signal_changed().connect(
                [this, dropdown, voice_ids, id, agent_name,
                 voice_status] {
                    const auto selected = dropdown->get_selected();
                    if (selected >= voice_ids->size()) return;
                    const std::string& voice = (*voice_ids)[selected];
                    voice_prefs_.setVoiceFor(id, voice);
                    try {
                        voice_prefs_.save();
                    } catch (const std::exception& e) {
                        voice_status->set_text(e.what());
                        return;
                    }
                    stop_agent_message_speech();
                    ensure_chat_tts();
                    chat_tts_->applyModel(
                        voice_prefs_.ttsModel());
                    chat_tts_->preview("Hi, I'm " + agent_name + ".",
                                       voice);
                });
        }
    };

    // Model change saves immediately and reloads the voice catalog for
    // the newly selected model (testing the current field values).
    model_dropdown->property_selected().signal_changed().connect(
        [this, model_dropdown, model_ids, active_model, updating_dropdown,
         refetch, address, port, chimp_key, voice_status] {
            if (*updating_dropdown) return;
            const auto sel = model_dropdown->get_selected();
            if (sel >= model_ids->size()) return;
            const std::string id = (*model_ids)[sel];
            if (id == *active_model) return;
            *active_model = id;
            voice_prefs_.setTtsModel(id);
            try {
                voice_prefs_.save();
            } catch (const std::exception& e) {
                voice_status->set_text(e.what());
                return;
            }
            refetch(voice_settings::makeLoopbackUrl(address->get_text(),
                                                    port->get_text()),
                    chimp_key->get_text(), id);
        });
    reconnect->signal_clicked().connect(
        [refetch, address, port, chimp_key, active_model] {
            refetch(voice_settings::makeLoopbackUrl(address->get_text(),
                                                    port->get_text()),
                    chimp_key->get_text(), *active_model);
        });
    refetch(chimpflow_url, chimpflow_api_key, *active_model);


    if (auto* r0 = sidebar->get_row_at_index(0)) sidebar->select_row(*r0);

    dialog->get_content_area()->append(*body);
    dialog->signal_response().connect(
        [this, dialog, name, chosen, tiles, address, port, chimp_key,
         connection_error](int r) {
            if (r == (int)Gtk::ResponseType::OK) {
                try {
                    voice_prefs_.setChimpflowUrl(voice_settings::makeLoopbackUrl(
                        address->get_text(), port->get_text()));
                    voice_prefs_.setChimpflowKey(chimp_key->get_text());
                    voice_prefs_.save();
                } catch (const std::exception& e) {
                    connection_error->set_text(e.what());
                    return;  // keep the dialog open for correction
                }
                stop_agent_message_speech();
                chat_tts_.reset();  // reconnect on the next preview/message
                display_name_ = name->get_text();
                user_avatar_  = *chosen;
                save_config();
                // Re-render the open thread so the new identity shows now.
                if (!current_thread_.empty()) {
                    last_message_id_.clear();
                    rendered_msg_ids_.clear();
                    while (auto* c = messages_box_.get_first_child())
                        messages_box_.remove(*c);
                    live_row_ = nullptr;
                    live_label_ = nullptr;
                    live_agent_key_.clear();
                    load_earlier_btn_ = nullptr;
                    has_more_history_ = false;
                    oldest_message_id_.clear();
                    loading_earlier_ = false;
                    rendered_.clear();
                    poll_chat();
                }
            }
            delete chosen;
            delete tiles;
            dialog->destroy();
        });
    dialog->present();
}

HiveWindow::HiveWindow() {
    voice_prefs_.load();
    set_title("HiveMind");
    set_default_size(1100, 760);

    Gtk::StyleContext::add_provider_for_display(
        Gdk::Display::get_default(),
        [] {
            auto p = Gtk::CssProvider::create();
            p->load_from_string(kCss);
            return p;
        }(),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    appearance_css_ = Gtk::CssProvider::create();
    Gtk::StyleContext::add_provider_for_display(
        Gdk::Display::get_default(), appearance_css_,
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    // ── header ────────────────────────────────────────────────────────────
    new_agent_btn_.signal_clicked().connect(
        sigc::mem_fun(*this, &HiveWindow::on_new_agent));
    new_thread_btn_.signal_clicked().connect(
        sigc::mem_fun(*this, &HiveWindow::on_new_thread));
    tasks_btn_.signal_clicked().connect(
        sigc::mem_fun(*this, &HiveWindow::on_new_task));
    connect_btn_.signal_clicked().connect(
        [this] { maybe_show_connect_dialog(); });
    settings_btn_.signal_clicked().connect(
        sigc::mem_fun(*this, &HiveWindow::on_settings));

    auto* volume_title = Gtk::make_managed<Gtk::Label>("Master volume");
    volume_title->set_halign(Gtk::Align::START);
    volume_title->add_css_class("heading");
    volume_box_.set_margin(12);
    volume_box_.append(*volume_title);
    volume_box_.append(volume_scale_);
    volume_box_.append(volume_mute_);
    volume_popover_.set_child(volume_box_);
    volume_popover_.set_parent(volume_btn_);
    if (auto schemas = Gio::SettingsSchemaSource::get_default();
        schemas && schemas->lookup("org.hivemind.Client", true)) {
        app_settings_ = Gio::Settings::create("org.hivemind.Client");
        hv::setMasterVolume(
            static_cast<float>(app_settings_->get_double("master-volume")));
    }
    volume_scale_.set_range(0.0, 100.0);
    volume_scale_.set_increments(1.0, 10.0);
    volume_scale_.set_value(hv::masterVolume() * 100.0);
    volume_scale_.set_draw_value(true);
    volume_scale_.set_value_pos(Gtk::PositionType::RIGHT);
    volume_scale_.set_digits(0);
    volume_scale_.set_size_request(220, -1);
    volume_scale_.set_tooltip_text("Volume for all Hive Dash audio");
    volume_mute_.set_active(hv::masterMuted());
    volume_mute_.set_tooltip_text(
        "Silence app audio without stopping playback or agents");
    set_accessible_label(volume_scale_, "Master volume percentage");
    set_accessible_label(volume_mute_, "Mute all app audio");
    volume_btn_.signal_clicked().connect(
        [this] { volume_popover_.popup(); });
    volume_scale_.signal_value_changed().connect(
        [this] { sync_master_volume_ui(); });
    volume_mute_.signal_toggled().connect(
        [this] { sync_master_volume_ui(); });

    header_.pack_start(new_agent_btn_);
    header_.pack_start(new_thread_btn_);
    header_.pack_start(tasks_btn_);
    header_.pack_end(connect_btn_);
    header_.pack_end(settings_btn_);
    header_.pack_end(volume_btn_);
    // CSD: install our HeaderBar AS the window titlebar so the compositor
    // doesn't draw a second (server-side) title bar above it.
    set_titlebar(header_);

    // ── sidebar ───────────────────────────────────────────────────────────
    // Section headers are full-width darker bands (CSS above) so they read
    // as titles, not list items. xalign keeps the text left while the band
    // spans the panel.
    roster_label_.add_css_class("hv-section");
    roster_label_.set_xalign(0.0f);
    threads_label_.add_css_class("hv-section");
    threads_label_.set_xalign(0.0f);

    roster_scroll_.set_child(roster_list_);
    roster_scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    roster_scroll_.set_size_request(240, 120);
    roster_scroll_.set_vexpand(true);
    threads_scroll_.set_child(threads_list_);
    threads_scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    threads_scroll_.set_vexpand(true);

    roster_list_.set_selection_mode(Gtk::SelectionMode::SINGLE);
    threads_list_.set_selection_mode(Gtk::SelectionMode::SINGLE);
    // Focus and selection can change during popup dismissal, list rebuilds
    // and keyboard navigation. Only activation opens a conversation.
    roster_list_.set_activate_on_single_click(true);
    roster_list_.signal_row_activated().connect(
        [this](Gtk::ListBoxRow* row) { activate_agent_row(row); });
    threads_list_.signal_row_selected().connect(
        [this](Gtk::ListBoxRow*) { on_thread_selected(); });

    sidebar_.add_css_class("hv-sidebar");
    // Agents / Threads split: draggable vertical paned (neither pane may
    // shrink away), position persisted as "sidebar_split" in config.json.
    auto* agents_panel = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    agents_panel->append(roster_label_);
    agents_panel->append(roster_scroll_);
    auto* threads_panel = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    threads_panel->append(threads_label_);
    threads_panel->append(threads_scroll_);
    auto* split = Gtk::make_managed<Gtk::Paned>(Gtk::Orientation::VERTICAL);
    split->set_start_child(*agents_panel);
    split->set_end_child(*threads_panel);
    split->set_shrink_start_child(false);
    split->set_shrink_end_child(false);
    split->set_vexpand(true);
    split->set_wide_handle(true);
    split->property_position().signal_changed().connect([this, split] {
        sidebar_split_ = split->get_position();
        if (split_save_pending_ || !alive_) return;
        split_save_pending_ = true;
        Glib::signal_timeout().connect_once([this] {
            split_save_pending_ = false;
            if (alive_) save_config();
        }, 800);
    });
    Glib::signal_idle().connect_once(
        [split, this] { split->set_position(sidebar_split_); });
    sidebar_.append(*split);

    // ── chat area ─────────────────────────────────────────────────────────
    status_label_.set_halign(Gtk::Align::START);
    status_label_.set_margin(6);
    status_label_.set_selectable(true);   // Phase 19: error ids are copyable
    chat_scroll_.set_child(messages_box_);
    chat_scroll_.set_vexpand(true);
    // Sticky-bottom chat: auto-scroll to the newest message whenever content
    // grows (thread opened, message arrives) UNLESS the user has scrolled
    // up to read; scrolling back to within ~10px of the bottom re-engages.
    {
        auto adj = chat_scroll_.get_vadjustment();
        adj->signal_changed().connect([this] {   // upper/page: new content or resize
            if (chat_stick_bottom_ && !chat_scroll_prog_)
                scroll_chat_to_bottom();
        });
        adj->property_value().signal_changed().connect([this] {
            if (chat_scroll_prog_) return;   // our own auto-scroll, not the user
            auto a = chat_scroll_.get_vadjustment();
            chat_stick_bottom_ =
                a->get_value() >= a->get_upper() - a->get_page_size() - 10.0;
        });
    }
    entry_.set_hexpand(true);
    entry_.set_placeholder_text("Message the team…  (Enter to send)");
    entry_.signal_activate().connect([this] { on_send(); });
    send_btn_.signal_clicked().connect([this] { on_send(); });
    send_btn_.add_css_class("suggested-action");
    // Phase 18: 📎 attach files (uploaded into the shared workspace).
    attach_btn_.set_label("📎");
    attach_btn_.set_tooltip_text(
        "Attach a file — saved into the shared workspace where agents can read it");
    set_accessible_button_label(attach_btn_, "Attach a file");
    attach_btn_.signal_clicked().connect([this] { on_attach(); });
    attach_clear_btn_.set_label("✕");
    attach_clear_btn_.set_tooltip_text("Drop pending attachments");
    set_accessible_button_label(attach_clear_btn_, "Drop pending attachments");
    attach_clear_btn_.add_css_class("flat");
    attach_clear_btn_.signal_clicked().connect([this] {
        pending_attachments_ = nlohmann::json::array();
        save_composer_draft();
        update_attach_row();
    });
    attach_label_.set_halign(Gtk::Align::START);
    attach_label_.set_hexpand(true);
    attach_label_.set_ellipsize(Pango::EllipsizeMode::END);
    attach_row_.set_margin_start(6);
    attach_row_.append(attach_spinner_);
    attach_row_.append(attach_label_);
    attach_row_.append(attach_clear_btn_);
    attach_row_.set_visible(false);
    composer_.set_margin(6);
    composer_.set_spacing(6);
    composer_.append(attach_btn_);
    composer_.append(entry_);
    steer_target_.set_visible(false);
    steer_btn_.set_sensitive(false);
    steer_btn_.set_tooltip_text("Guide the active turn with text. Send queues a separate message.");
    steer_btn_.signal_clicked().connect([this] { on_send(true); });
    composer_.append(steer_target_);
    composer_.append(steer_btn_);
    composer_.append(send_btn_);

    thread_title_.add_css_class("heading");
    thread_title_.set_halign(Gtk::Align::START);
    thread_title_.set_margin_start(6);
    thread_title_.set_ellipsize(Pango::EllipsizeMode::END);
    chat_box_.append(thread_title_);
    chat_box_.append(status_label_);
    chat_box_.append(chat_scroll_);
    chat_box_.append(attach_row_);
    chat_box_.append(composer_);
    usage_label_.set_halign(Gtk::Align::FILL);
    usage_label_.set_xalign(0);
    usage_label_.set_margin_start(10);
    usage_label_.set_margin_end(10);
    usage_label_.set_margin_bottom(6);
    usage_label_.set_wrap(true);
    usage_label_.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    usage_label_.add_css_class("caption");
    usage_label_.set_visible(false);
    chat_box_.append(usage_label_);

    // The chat stays mounted on the right. Only the left child switches
    // between the existing Agents/Threads sidebar and an embedded VoiceView.
    left_stack_.add(sidebar_, "sidebar");
    paned_.set_start_child(left_stack_);
    paned_.set_end_child(chat_box_);
    paned_.set_position(main_split_);
    paned_.set_vexpand(true);
    // Persist the sidebar/chat split exactly like the Agents/Threads one
    // (debounced — drags fire position-changed continuously).
    paned_.property_position().signal_changed().connect([this] {
        main_split_ = paned_.get_position();
        if (split_save_pending_ || !alive_) return;
        split_save_pending_ = true;
        Glib::signal_timeout().connect_once([this] {
            split_save_pending_ = false;
            if (alive_) save_config();
        }, 800);
    });
    root_.append(paned_);
    set_child(root_);

    // ── async plumbing ────────────────────────────────────────────────────
    dispatcher_connection_ = dispatcher_.connect([this] {
        std::vector<std::function<void()>> jobs;
        {
            std::lock_guard<std::mutex> lk(queue_m_);
            jobs.swap(done_queue_);
        }
        for (auto& j : jobs) {
            // Per-job guard: one throwing job must not kill the rest of
            // the batch — an exception escaping a GTK handler silently
            // kills the callback (2026-09-14 empty-roster incident).
            try { j(); }
            catch (const std::exception& e) {
                std::fprintf(stderr, "[hive-client] UI job threw: %s\n",
                             e.what());
            } catch (...) {
                std::fprintf(stderr, "[hive-client] UI job threw (unknown)\n");
            }
        }
    });

    // 1.5 s poll: chat stream and roster state.
    poll_timer_ = Glib::signal_timeout().connect([this] {
        // While the connect dialog is up, every request would 401 and (pre-fix)
        // spawn yet another modal dialog. Skip polling until we're connected.
        if (connect_dialog_ || api_.api_key().empty()) return alive_;
        try {
            poll_chat();
            poll_roster();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[hive-client] poll threw: %s\n", e.what());
        } catch (...) {}
        return alive_;
    }, 1500);

    // 10 s thread-list poll: pair threads created by agents messaging
    // each other (and activity badges on existing threads) appear without
    // waiting for a user action. refresh_threads() is signature-gated,
    // so this only rebuilds the list when something actually changed.
    threads_timer_ = Glib::signal_timeout().connect([this] {
        if (connect_dialog_ || api_.api_key().empty()) return alive_;
        try { refresh_threads(); }
        catch (const std::exception& e) {
            std::fprintf(stderr, "[hive-client] threads poll threw: %s\n",
                         e.what());
        } catch (...) {}
        return alive_;
    }, 10000);

    load_config();
    // Restore persisted geometry: window size + sidebar/chat split. The split
    // is applied from idle — a Paned ignores set_position before it has an
    // allocation (same trick as the Agents/Threads split above).
    set_default_size(window_w_, window_h_);
    Glib::signal_idle().connect_once(
        [this] { paned_.set_position(main_split_); });
    // Track user resizes (debounced persist). GTK4 mirrors user resizes into
    // default-width/height; skip while maximized so restoring never bakes in
    // the fullscreen dimensions.
    auto on_resize = [this] {
        if (is_maximized()) return;
        window_w_ = property_default_width().get_value();
        window_h_ = property_default_height().get_value();
        if (split_save_pending_ || !alive_) return;
        split_save_pending_ = true;
        Glib::signal_timeout().connect_once([this] {
            split_save_pending_ = false;
            if (alive_) save_config();
        }, 800);
    };
    property_default_width().signal_changed().connect(on_resize);
    property_default_height().signal_changed().connect(on_resize);
    // Snapshot everything one last time on the way out.
    signal_close_request().connect([this] {
        if (!is_maximized() && get_width() > 0 && get_height() > 0) {
            window_w_ = get_width();
            window_h_ = get_height();
        }
        main_split_ = paned_.get_position();
        // GtkApplication may quit after the last window closes without
        // running this window's C++ destructor first. Close the global
        // portal session NOW, rather than relying on process-exit D-Bus
        // disconnection. Do NOT destroy VoiceView inside close-request:
        // GTK is still unwinding its window/widget tree; normal teardown
        // remains in the destructor (or process exit). alive_ also rejects
        // any portal activation that was already queued before unbind.
        alive_ = false;
        ++voice_request_;
        voice_shortcuts_.reset();
        save_config();
        return false;   // let the close proceed
    }, false);
    follow_system_theme();   // Phase 37: track GNOME Dark/Light
    setup_icons();   // persistent icon structure, once
    apply_theme();   // dark/light + initial pixbuf tint
    apply_font_scale();
    set_status("Connecting to hive-server…");
    if (api_.api_key().empty())
        maybe_show_connect_dialog();
    else
        refresh_all();
}

HiveWindow::~HiveWindow() {
    alive_ = false;
    volume_popover_.unparent();
    dispatcher_connection_.disconnect();
    {
        std::lock_guard<std::mutex> lk(async_->queue_m);
        async_->done_queue.clear();
    }
    ++voice_request_;
    show_sidebar();  // joins the voice worker/audio engines before members die
    chat_tts_.reset();
    chat_audio_.reset();
    stop_active_video();
    video_player_.set_paintable(Glib::RefPtr<Gdk::Paintable>{});
    active_video_media_.reset();
    poll_timer_.disconnect();
    threads_timer_.disconnect();
}

// ── connection config (Phase 9) ─────────────────────────────────────────────

void HiveWindow::load_config() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path{std::getenv("HOME") ? std::getenv("HOME") : "."}
                 / ".config" / "hivemind";
    std::ifstream f{dir / "config.json"};
    if (!f) return;
    try {
        auto j = json::parse(f);
        server_url_ = j.value("server", server_url_);
        api_.set_connection(server_url_, j.value("api_key", ""));
        display_name_ = j.value("display_name", "");
        user_avatar_  = j.value("user_avatar", "");
        font_scale_   = j.value("font_scale", 1.0);
        sidebar_split_ = j.value("sidebar_split", 320);
        main_split_   = std::clamp(j.value("main_split", 260), 120, 1200);
        window_w_     = std::clamp(j.value("window_w", 1100), 400, 7680);
        window_h_     = std::clamp(j.value("window_h", 760), 300, 4320);
    } catch (...) {}
}

void HiveWindow::save_config() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path{std::getenv("HOME") ? std::getenv("HOME") : "."}
                 / ".config" / "hivemind";
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path file = dir / "config.json";
    std::ofstream f{file, std::ios::trunc};
    f << json{{"server", server_url_}, {"api_key", api_.api_key()},
{"display_name", display_name_},
              {"user_avatar", user_avatar_}, {"font_scale", font_scale_},
              {"sidebar_split", sidebar_split_},
              {"main_split", main_split_},
              {"window_w", window_w_}, {"window_h", window_h_}}.dump(2);
    f.close();
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write, ec);
}

void HiveWindow::maybe_show_connect_dialog() {
    if (!alive_) return;
    // gtkmm4 dialogs are NON-BLOCKING: present() returns immediately and the
    // response arrives later via signal_response(). Without this guard every
    // 401 from the poll timer stacked another modal dialog on screen.
    if (connect_dialog_) {
        connect_dialog_->present();   // raise the existing one, don't stack
        return;
    }

    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    connect_dialog_ = dialog;
    install_dialog_titlebar(*dialog, "Connect to server");
    dialog->signal_destroy().connect([this] { connect_dialog_ = nullptr; });

    dialog->set_title("Connect to hive-server");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    auto* cancel_btn = dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    auto* ok_btn = dialog->add_button("Connect", Gtk::ResponseType::OK);
    ok_btn->add_css_class("suggested-action");
    dialog->set_default_response(Gtk::ResponseType::OK);

    auto* grid = Gtk::make_managed<Gtk::Grid>();
    grid->set_margin(12);
    grid->set_row_spacing(8);
    grid->set_column_spacing(8);
    auto* server = Gtk::make_managed<Gtk::Entry>();
    server->set_text(server_url_);
    auto* key = Gtk::make_managed<Gtk::Entry>();
    key->set_text(api_.api_key());
    key->set_placeholder_text("API key (hm_…)");
    key->set_visibility(false);
    auto* sl = Gtk::make_managed<Gtk::Label>("Server");
    sl->set_halign(Gtk::Align::END);
    auto* kl = Gtk::make_managed<Gtk::Label>("API key");
    kl->set_halign(Gtk::Align::END);
    auto* error = Gtk::make_managed<Gtk::Label>();
    error->add_css_class("error");
    error->set_visible(false);
    error->set_wrap(true);
    error->set_max_width_chars(56);
    grid->attach(*sl, 0, 0);
    grid->attach(*server, 1, 0);
    grid->attach(*kl, 0, 1);
    grid->attach(*key, 1, 1);
    grid->attach(*error, 0, 2, 2);
    server->set_hexpand(true);
    key->set_hexpand(true);
    dialog->get_content_area()->append(*grid);

    dialog->signal_response().connect(
        [this, dialog, server, key, error, cancel_btn, ok_btn](int response) {
            // Any non-OK response — Cancel, Escape, window close (DELETE_EVENT)
            // — just dismisses. Never save or retry from here.
            if (response != Gtk::ResponseType::OK) {
                dialog->destroy();
                set_status("Not connected — press Connect to enter server details.");
                return;
            }
            const std::string url = server->get_text();
            const std::string k = key->get_text();
            if (url.empty() || k.empty()) {
                error->set_text("Server and API key are both required.");
                error->set_visible(true);
                return;   // keep the dialog open
            }
            // Verify the credentials asynchronously BEFORE committing them
            // (shared with the UiApi connect action — same probe+save path).
            error->set_text("Checking connection…");
            error->set_visible(true);
            cancel_btn->set_sensitive(false);
            ok_btn->set_sensitive(false);
            server->set_sensitive(false);
            key->set_sensitive(false);
            connect_with_credentials(url, k,
                [this, dialog, error, cancel_btn, ok_btn,
                 server, key](const std::string& err) {
                    if (!alive_ || connect_dialog_ != dialog) return;
                    if (!err.empty()) {
                        error->set_text("Connection failed: " + err);
                        cancel_btn->set_sensitive(true);
                        ok_btn->set_sensitive(true);
                        server->set_sensitive(true);
                        key->set_sensitive(true);
                        return;   // keep the dialog open for a retry
                    }
                    dialog->destroy();
                });
        });
    dialog->present();
}

// Probe-then-commit. Used by the Connect dialog AND the UiApi connect action
// (one code path — a headless test exercises the real login flow).
void HiveWindow::connect_with_credentials(const std::string& url,
                                          const std::string& key,
                                          std::function<void(std::string)> done) {
    run_async([this, async = async_, url, key, done = std::move(done)]() mutable {
        std::string err;
        try {
            ApiClient probe{url};
            probe.set_api_key(key);
            probe.list_agents();   // throws on network/auth failure
        } catch (const std::exception& e) {
            err = e.what();
        }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, url, key, err, done = std::move(done)] {
                if (!alive_) return;
                if (err.empty()) {
                    show_sidebar();
                    server_url_ = url;
                    async->api.set_connection(server_url_, key);
                    save_config();
                    refresh_all();
                }
                done(err);
            });
        }
        async->dispatcher.emit();
    });
}

// ── async plumbing ──────────────────────────────────────────────────────────

void HiveWindow::run_async(std::function<void()> work) {
    auto async = async_;
    std::thread([this, async = std::move(async),
                 work = std::move(work)]() mutable {
        try {
            work();
        } catch (const std::exception& e) {
            std::string msg = e.what();
            {
                std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back([this, msg] {
                    if (!alive_) return;
                    set_status("Error: " + msg);
                    if (msg.find("401") != std::string::npos ||
                        msg.find("bearer") != std::string::npos ||
                        msg.find("api key") != std::string::npos)
                        maybe_show_connect_dialog();
                });
            }
        } catch (...) {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this] {
                if (alive_) set_status("Error: unknown background failure");
            });
        }
        // Every worker gets exactly one guaranteed final wake. Some older
        // paths also emit before returning; Glib::Dispatcher coalesces those
        // redundant notifications, while paths that forgot cannot strand
        // their completed UI work in the queue.
        async->dispatcher.emit();
    }).detach();
}

void HiveWindow::update_approval() {
    for (const auto& agent : agents_) {
        auto status = agent.value("cli_status",json::object());
        if (!status.contains("approval")) continue;
        auto prompt = status.at("approval");
        auto key = prompt.value("task","") + ":" + prompt.value("id","");
        if (approval_key_ == key) return;
        if (approval_dialog_) approval_dialog_->destroy();
        approval_key_ = key;
        auto* dialog = Gtk::make_managed<Gtk::Dialog>();
        approval_dialog_ = dialog;
        auto title = agent.value("name","Agent") + " requests approval";
        dialog->set_title(title);
        install_dialog_titlebar(*dialog, title);
        dialog->set_transient_for(*this);
        dialog->set_modal(true);
        dialog->add_button("Deny", Gtk::ResponseType::CANCEL);
        dialog->add_button("Allow once", Gtk::ResponseType::OK);
        dialog->set_default_response(Gtk::ResponseType::CANCEL);
        auto* label = Gtk::make_managed<Gtk::Label>(prompt.value("detail",""));
        label->set_margin(16);
        label->set_wrap(true);
        label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        label->set_max_width_chars(60);
        label->set_selectable(true);
        auto* scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
        scroll->set_min_content_width(420);
        scroll->set_min_content_height(180);
        scroll->set_child(*label);
        dialog->get_content_area()->append(*scroll);
        dialog->signal_response().connect([this,dialog,id=agent.value("id",""),prompt](int response){
            approval_dialog_ = nullptr;
            bool approved = response == Gtk::ResponseType::OK;
            run_async([async=async_,id,prompt,approved]{async->api.answer_approval(id,prompt,approved);});
            dialog->destroy();
        });
        dialog->present();
        return;
    }
    approval_key_.clear();
    if (approval_dialog_) {
        approval_dialog_->destroy();
        approval_dialog_ = nullptr;
    }
}

void HiveWindow::update_usage_bar() {
    update_approval();
    auto ids = json::array();
    if (!current_thread_.empty()) {
        if (!current_dm_agent_.empty()) ids.push_back(current_dm_agent_);
        else for (const auto& thread : threads_)
            if (thread.value("id", "") == current_thread_)
                ids = thread.value("agent_ids", json::array());
    }
    UsageBar bar;
    auto now = std::time(nullptr);
    for (const auto& agent : agents_) {
        if (std::find(ids.begin(), ids.end(), agent.value("id", "")) == ids.end()) continue;
        try { bar.add(agent, now); }
        catch (const json::exception&) {}  // optional, mixed-version telemetry
    }
    if (usage_label_.get_label().raw() != bar.markup)
        usage_label_.set_markup(bar.markup);
    if (usage_label_.get_tooltip_text().raw() != bar.detail)
        usage_label_.set_tooltip_text(bar.detail);
    usage_label_.set_visible(!bar.markup.empty());
}

void HiveWindow::update_connection_counts() {
    set_status("Connected — " + std::to_string(agents_.size()) +
               (agents_.size() == 1 ? " agent, " : " agents, ") +
               std::to_string(threads_.size()) + (threads_.size() == 1 ? " thread" : " threads"));
}

void HiveWindow::set_status(const std::string& text) {
    status_label_.set_text(text);
}

// ── data loading ────────────────────────────────────────────────────────────

void HiveWindow::refresh_all() {
    run_async([this, async = async_] {
        json agents = async->api.list_agents();
        json threads = async->api.list_threads();
        json workers = json::object();
        try { workers = async->api.list_workers(); } catch (...) {}
        json groups = json::object();
        try { groups = async->api.list_thread_groups(); } catch (...) {}
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, agents, threads, workers, groups] {
                if (!alive_) return;
                agents_ = agents.value("agents", json::array());
                threads_ = threads.value("threads", json::array());
                workers_ = workers.value("workers", json::array());
                thread_groups_ = groups.value("groups", json::array());
                process_thread_activity();
                rebuild_roster();
                rebuild_thread_list();
                // Chat-first UX: open the most recent conversation automatically.
                if (current_thread_.empty() && !threads_.empty()) {
                    activate_conversation(threads_[0].at("id").get<std::string>());
                    if (auto* row = threads_list_.get_row_at_index(0))
                        threads_list_.select_row(*row);
                }
                update_connection_counts();
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::refresh_threads() {
    run_async([this, async = async_] {
        json threads = async->api.list_threads();
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, threads] {
                if (!alive_) return;
                auto arr = threads.value("threads", json::array());
                // Change signature: id + title + last_activity per row.
                // New pair thread (agents talking) → new id; new message
                // in any thread → last_activity moves. Skip the rebuild
                // entirely when nothing changed (10s poll would otherwise
                // rebuild the list ~500×/h for nothing).
                std::string sig;
                for (const auto& t : arr) {
                    sig += t.value("id", "");          sig += '\x1f';
                    sig += t.value("title", "");       sig += '\x1f';
                    sig += t.value("last_activity", ""); sig += '\x1e';
                }
                if (sig == threads_sig_) return;
                threads_sig_ = std::move(sig);
                threads_ = std::move(arr);
                if (status_label_.get_text().raw().starts_with("Connected — "))
                    update_connection_counts();
                std::erase_if(threads_.get_ref<json::array_t&>(), [](const json& t) { return t.value("kind","")=="user"; });
                if (!current_dm_agent_.empty()) {
                    bool dm_still_exists = false;
                    for (const auto& t : threads_) {
                        auto ids = t.value("agent_ids", json::array());
                        if (ids.size() == 1 && ids[0].is_string() &&
                            ids[0].get<std::string>() == current_dm_agent_) {
                            dm_still_exists = true; break;
                        }
                    }
                    if (!dm_still_exists) current_dm_agent_.clear();
                }
                process_thread_activity();
                rebuild_thread_list();
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::maybe_post_user_read(const std::string& tid) {
    const auto now = std::chrono::steady_clock::now();
    if (tid == last_read_post_thread_ &&
        now - last_read_post_ < std::chrono::seconds(10))
        return;
    last_read_post_ = now;
    last_read_post_thread_ = tid;
    // Fire-and-forget: a failed read-mark must never surface in the UI.
    run_async([this, async = async_, tid] {
        try { async->api.mark_thread_read(tid); } catch (...) {}
    });
}

void HiveWindow::poll_chat() {
    if (current_thread_.empty()) return;
    std::string tid = current_thread_;
    std::string after = last_message_id_;
    run_async([this, async = async_, tid, after] {
        json msgs = async->api.list_messages(tid, after);
        json act = async->api.activity(tid);
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, tid, msgs, act, after] {
                if (!alive_ || tid != current_thread_) return;
                auto arr = msgs.value("messages", json::array());
                bool any_new = false;
                for (auto& m : arr) {
                    // Dedupe: a concurrent poll that snapshotted the same
                    // `after` cursor returns these messages too — render
                    // each id once. (last_message_id_ only advances in this
                    // callback, so overlapping fetches overlap in results.)
                    const std::string mid = m.value("id", "");
                    if (!mid.empty() && !rendered_msg_ids_.insert(mid).second)
                        continue;
                    append_message_bubble(
                        m.value("sender_kind", ""),
                        m.value("sender_id", ""),
                        m.value("sender_kind", "") == "agent"
                            ? agent_name_of(agents_, m.value("sender_id", ""))
                            : (m.value("sender_kind", "") == "user" ? user_label() : "system"),
                        m.value("body", ""),
                        m.value("created_at", ""),
                        m.value("attachments", json::array()),
                        m.value("stats", json::object()));
                    last_message_id_ = m.value("id", last_message_id_);
                    any_new = true;
                }
                if (any_new) maybe_post_user_read(tid);
                // Phase 55: the initial load (empty `after`) is the
                // bounded window — record paging state. Live polls carry
                // no has_more key; leave the state alone there.
                if (after.empty()) {
                    has_more_history_ = msgs.value("has_more", false);
                    if (!arr.empty())
                        oldest_message_id_ = arr.front().value("id", "");
                    update_load_earlier_row();
                }
                // Sticky-bottom scroll happens via the vadjustment "changed"
                // handler (fires once the new bubbles are laid out).
                bool busy = act.value("busy", false);
                thread_busy_ = busy;
                std::vector<std::string> ids;
                std::vector<Glib::ustring> names;
                for (auto& turn : act.value("turns", json::array())) {
                    if (!turn.value("can_steer", false)) continue;
                    ids.push_back(turn.at("task_id").get<std::string>());
                    names.emplace_back(turn.value("agent_name", "?"));
                }
                if (ids != steer_tasks_) {
                    steer_tasks_ = std::move(ids);
                    steer_target_.set_model(Gtk::StringList::create(names));
                    steer_target_.set_selected(0);
                    steer_target_.set_visible(names.size() > 1);
                    set_composer_enabled(!tid.empty());
                }
                if (busy) {
                    std::string who;
                    for (auto& t : act.value("turns", json::array()))
                        if (!t.value("done", true)) {
                            if (!who.empty()) who += ", ";
                            who += t.value("agent_name", "?");
                        }
                    set_status(who + " is working…");
                }
                update_live_bubble(act.value("turns", json::array()));
            });
        }
        async->dispatcher.emit();
    });
}

// Roster activity poll (Phase 27): the spinner/state tag must track live
// turns even when the user isn't in that agent's chat. Rebuild ONLY when
// the busy/state signature changes — rebuilding rows every tick would
// fight the user's selection/scroll.
void HiveWindow::poll_roster() {
    run_async([this, async = async_] {
        json agents = async->api.list_agents();
        // Worker online flags drive the roster grouping — a worker going
        // up/down must rebuild the list even when no agent state changed.
        json workers = json::object();
        try { workers = async->api.list_workers(); } catch (...) {}
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, agents, workers] {
                if (!alive_) return;
                auto arr = agents.value("agents", json::array());
                auto warr = workers.value("workers", json::array());
                // The embedded voice view consumes the SAME fresh roster
                // snapshot as the working Agents list. Do this before the
                // signature early-return so its first snapshot always lands.
                if (voice_) voice_->updateAgents(voice_agent_infos(arr));
                std::string sig;
                for (auto& a : arr) {
                    sig += a.value("id", "") + ":" +
                           (a.value("busy", false) ? "1" : "0") + ":" +
                           a.value("state", "") + ":" +
                           a.value("name", "") + ":" + a.value("cli", json::object()).dump() + ":" +
                           a.value("worker", "") + ";";
                }
                sig += "|";
                for (auto& w : warr) {
                    sig += w.value("name", "") + ":" +
                           (w.value("online", false) ? "1" : "0") + ";";
                }
                agents_ = std::move(arr);
                update_usage_bar();  // also age out quotas when roster state is unchanged
                if (sig == roster_sig_) return;
                roster_sig_ = sig;
                workers_ = warr;
                if (status_label_.get_text().raw().starts_with("Connected — "))
                    update_connection_counts();
                rebuild_roster();
            });
        }
        async->dispatcher.emit();
    });
}

// ── rendering ───────────────────────────────────────────────────────────────

void HiveWindow::rebuild_roster() {
    // Preserve the user's selection: removing a ListBoxRow destroys it and
    // silently clears the selection (the "agent unselects itself" bug —
    // any agent's busy/state flip triggers a rebuild on the 1.5s poll).
    std::string selected_id;
    if (auto* sel = roster_list_.get_selected_row())
        if (auto* id = static_cast<std::string*>(sel->get_data("agent_id")))
            selected_id = *id;

    while (auto* row = roster_list_.get_row_at_index(0))
        roster_list_.remove(*row);

    // ── group agents by hive-worker (mirrors the Android app) ─────────
    // Online workers sort first (alphabetically), offline workers last.
    // Offline groups start collapsed and greyed out; the collapsed set
    // survives poll rebuilds so a manual expand/collapse sticks.
    std::unordered_map<std::string, bool> online_by_worker;
    for (auto& w : workers_)
        online_by_worker[w.value("name", "")] = w.value("online", false);

    struct Group {
        std::string worker;
        bool online;
        std::vector<json> agents;
    };
    std::map<std::string, std::vector<json>> by_worker;
    for (auto& a : agents_) {
        std::string w = a.value("worker", "");
        if (w.empty()) w = "hub";
        by_worker[w].push_back(a);
    }
    std::vector<Group> groups;
    for (auto& [w, list] : by_worker) {
        // An agent homed on a worker that isn't enrolled any more is
        // treated as offline — it can't be running.
        auto it = online_by_worker.find(w);
        groups.push_back({w, it != online_by_worker.end() && it->second,
                          std::move(list)});
    }
    std::sort(groups.begin(), groups.end(),
              [](const Group& a, const Group& b) {
                  if (a.online != b.online) return a.online > b.online;
                  return a.worker < b.worker;
              });
    for (auto& g : groups)
        if (known_workers_.insert(g.worker).second && !g.online)
            collapsed_workers_.insert(g.worker);

    for (auto& g : groups) {
        const bool expanded = !collapsed_workers_.count(g.worker);

        // ── worker group header: chevron + "name · N" + online pill ──
        auto* hbox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        hbox->set_margin_top(6);
        hbox->set_margin_bottom(2);
        hbox->set_margin_start(6);
        hbox->set_margin_end(6);
        auto* chevron = Gtk::make_managed<Gtk::Label>(expanded ? "\u25be" : "\u25b8");
        chevron->add_css_class("hv-worker-chevron");
        chevron->set_valign(Gtk::Align::CENTER);
        auto* wname = Gtk::make_managed<Gtk::Label>(
            g.worker + " \u00b7 " + std::to_string(g.agents.size()));
        wname->set_halign(Gtk::Align::START);
        wname->set_hexpand(true);
        wname->add_css_class("hv-worker-header");
        wname->set_valign(Gtk::Align::CENTER);
        auto* wpill = Gtk::make_managed<Gtk::Label>(g.online ? "online" : "offline");
        wpill->add_css_class(g.online ? "hv-state-ready" : "hv-state-down");
        wpill->set_valign(Gtk::Align::CENTER);
        hbox->append(*chevron);
        hbox->append(*wname);
        hbox->append(*wpill);
        auto* hrow = Gtk::make_managed<Gtk::ListBoxRow>();
        hrow->set_child(*hbox);
        hrow->set_selectable(false);    // headers never enter agent selection
        hrow->set_activatable(false);
        hrow->set_data("worker_name", new std::string(g.worker),
                       [](void* p) { delete static_cast<std::string*>(p); });
        if (!g.online) hrow->add_css_class("hv-worker-offline");
        // Click the header: expand/collapse the group.
        auto hclick = Gtk::GestureClick::create();
        hclick->set_button(GDK_BUTTON_PRIMARY);
        hclick->signal_pressed().connect(
            [this, worker = g.worker](int, double, double) {
                if (!collapsed_workers_.erase(worker))
                    collapsed_workers_.insert(worker);
                rebuild_roster();
            });
        hrow->add_controller(hclick);
        roster_list_.append(*hrow);

        if (!expanded) continue;
        for (auto& a : g.agents) {
            auto* row_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
            row_box->set_margin_top(4);
            row_box->set_margin_bottom(4);
            row_box->append(*make_avatar(a.value("name", "?"), false, 40,
                                         a.value("avatar", "")));
            auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
            box->set_valign(Gtk::Align::CENTER);
            auto* name = Gtk::make_managed<Gtk::Label>(a.value("name", "?"));
            name->set_halign(Gtk::Align::START);
            name->add_css_class("heading");
            // v2 presence: fleet heartbeat states are down / starting / ready /
            // acting / restarting. Spinner when busy, a colored state tag
            // always, so "down" agents are visibly offline.
            std::string st_ = a.value("state", "down");
            for (auto& ch : st_) ch = (char)tolower((unsigned char)ch);
            // Brain state machine (hive-brain, via worker heartbeats):
            // understanding/planning/acting/verifying/documenting/compressing
            // are active phases.
            const bool working = a.value("busy", false) ||
                st_ == "acting" || st_ == "starting" || st_ == "restarting" ||
                st_ == "understanding" || st_ == "planning" ||
                st_ == "verifying" || st_ == "documenting" ||
                st_ == "compressing";
            if (working) {
                auto* spin = Gtk::make_managed<Gtk::Spinner>();
                spin->start();
                spin->set_valign(Gtk::Align::CENTER);
                spin->set_tooltip_text("Working...");
                row_box->append(*spin);
            }
            {
                std::string label = st_;
                auto* tag = Gtk::make_managed<Gtk::Label>(label);
                tag->add_css_class(
                    st_ == "ready" || st_ == "idle"   ? "hv-state-ready" :
                    st_ == "down"  || st_ == "error" ||
                    st_ == "cancelled"                ? "hv-state-down"  :
                                                        "hv-state-tag");
                tag->set_valign(Gtk::Align::CENTER);
                row_box->append(*tag);
            }
            auto* role = Gtk::make_managed<Gtk::Label>(a.value("role", ""));
            role->set_halign(Gtk::Align::START);
            role->set_ellipsize(Pango::EllipsizeMode::END);
            role->set_max_width_chars(28);
            role->add_css_class("dim-label");
            box->append(*name);
            box->append(*role);
            row_box->append(*box);
            auto* row = Gtk::make_managed<Gtk::ListBoxRow>();
            row->set_child(*row_box);
            row->set_data("agent_id", new std::string(a.value("id", "")),
                          [](void* p) { delete static_cast<std::string*>(p); });
            // Claim secondary clicks before GtkListBox handles the gesture.
            // The controller owns this callback, so avoid a reference cycle.
            auto rc = Gtk::GestureClick::create();
            rc->set_button(GDK_BUTTON_SECONDARY);
            rc->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
            rc->signal_pressed().connect(
                [this, rc = rc.get(), agent = a](int, double x, double y) {
                    rc->set_state(Gtk::EventSequenceState::CLAIMED);
                    show_agent_menu(*rc->get_widget(), agent, x, y);
                });
            row->add_controller(rc);
            if (!g.online) row->add_css_class("hv-offline");
            roster_list_.append(*row);
        }
    }

    if (!selected_id.empty()) {
        for (int i = 0; auto* row = roster_list_.get_row_at_index(i); ++i) {
            auto* id = static_cast<std::string*>(row->get_data("agent_id"));
            if (id && *id == selected_id) { roster_list_.select_row(*row); break; }
        }
    }
}

// Desktop notification via the app ID (com.hivemind.client). Best-effort:
// if the portal/notification daemon is absent this is a silent no-op.
void HiveWindow::notify(const Glib::ustring& title, const Glib::ustring& body) {
    auto app = get_application();
    if (!app) return;
    auto n = Gio::Notification::create(title);
    n->set_body(body);
    n->set_icon(themed_icon_pixbuf("hive", 48, dark_mode_));
    app->send_notification("hivemind-activity", n);
}

// After each threads refresh: badge rows with unseen activity, and pop a
// desktop notification for threads we're not looking at while the window
// is unfocused. First call only seeds the baseline (no storm at startup).
void HiveWindow::process_thread_activity() {
    for (auto& t : threads_) {
        const std::string id = t.value("id", "");
        const std::string act = t.value("last_activity", "");
        if (id.empty()) continue;
        // First pass ever: record the baseline, notify/badge nothing.
        if (!activity_seeded_) { last_seen_activity_[id] = act; continue; }
        // The thread on screen is always considered seen.
        if (id == current_thread_) { last_seen_activity_[id] = act; continue; }
        // Other threads: notify on new activity while unfocused. The badge
        // itself is computed in rebuild_thread_list() from this same map —
        // last_seen stays untouched here so the badge persists.
        auto it = last_seen_activity_.find(id);
        const bool is_newer = !act.empty() &&
                              (it == last_seen_activity_.end() || act > it->second);
        if (is_newer && it != last_seen_activity_.end() && !is_active()) {
            std::string title = t.value("title", "");
            if (title.empty())
                for (auto& aid : t.value("agent_ids", json::array())) {
                    if (!title.empty()) title += ", ";
                    title += agent_name_of(agents_, aid.get<std::string>());
                }
            notify(title, "New messages in this thread");
        }
    }
    activity_seeded_ = true;
}

// Phase 67: smart-bucket derivation (computed client-side, never
// stored hub-side). Routine threads have repeatedly shipped with the
// wrong kind on the hub (deploy lag ahead of the 2026-09-23 re-tag
// migration, agent-created threads titled "routine: …" as plain dm),
// but they all carry the "routine: " title prefix — trust the prefix
// over kind so the Routines bucket can't silently empty out.
static std::string thread_smart_bucket(const json& t) {
    if (t.value("title", "").rfind("routine: ", 0) == 0)
        return "smart:routines";
    const std::string k = t.value("kind", "");
    if (k == "dm") return "smart:you";
    if (k == "group") return "smart:chatter";
    return "smart:routines";
}

void HiveWindow::rebuild_thread_list() {
    if (!group_ui_loaded_) { load_group_ui_state(); group_ui_loaded_ = true; }
    while (auto* row = threads_list_.get_row_at_index(0))
        threads_list_.remove(*row);

    // Phase 67: bucket threads into groups. Hub membership ("group_id")
    // wins; then a client-local override (Phase 67b — a smart bucket the
    // user forced via Move to group); then the smart bucket.
    struct Bucket { std::string id, name; bool custom; std::vector<json> items; };
    std::vector<Bucket> buckets{{"smart:you", "You & agents", false, {}}};
    for (auto& g : thread_groups_)
        buckets.push_back({g.value("id", ""), g.value("name", ""), true, {}});
    buckets.push_back({"smart:chatter", "Agent chatter", false, {}});
    buckets.push_back({"smart:routines", "Routines", false, {}});

    // Drop overrides for threads deleted while the client was closed.
    // Guarded on a non-empty threads_: an empty list is a freshly
    // started client mid-first-poll, not a wipe signal.
    if (!threads_.empty()) {
        bool pruned = false;
        for (auto it = thread_bucket_overrides_.begin();
             it != thread_bucket_overrides_.end();) {
            const std::string& tid = it->first;
            const bool alive = std::any_of(threads_.begin(), threads_.end(),
                [&tid](const json& t) {
                    return t.value("id", "") == tid;
                });
            if (alive) { ++it; continue; }
            it = thread_bucket_overrides_.erase(it);
            pruned = true;
        }
        if (pruned) save_group_ui_state();
    }

    for (auto& t : threads_) {
        const std::string bid = thread_bucket_id(t);
        Bucket* home = nullptr;
        for (auto& b : buckets)
            if (b.id == bid) { home = &b; break; }
        if (!home && bid.rfind("smart:", 0) != 0)
            // Hub group_id names a group this client hasn't loaded
            // (deleted elsewhere, refresh in flight) — fall back smart.
            for (auto& b : buckets)
                if (b.id == thread_smart_bucket(t)) { home = &b; break; }
        if (home) home->items.push_back(t);
    }

    // One thread row — the pre-groups rendering, unchanged.
    auto render_thread_row = [this](const json& t) {
        std::string title = t.value("title", "");
        if (title.empty()) {
            for (auto& id : t.value("agent_ids", json::array())) {
                if (!title.empty()) title += ", ";
                title += agent_name_of(agents_, id.get<std::string>());
            }
        }
        auto* label = Gtk::make_managed<Gtk::Label>(title);
        label->set_halign(Gtk::Align::START);
        label->set_ellipsize(Pango::EllipsizeMode::END);
        label->set_hexpand(true);
        auto* row_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        row_box->set_margin(6);
        row_box->append(*label);
        // Unread dot (Phase 66c): hub-computed from the PERSISTED
        // "user" read mark — survives restarts.
        const std::string tid = t.value("id", "");
        const bool unread = t.value("unread", 0) > 0 && tid != current_thread_;
        if (unread) {
            auto* dot = Gtk::make_managed<Gtk::Label>("\u25CF");  // ●
            dot->add_css_class("hv-unread-dot");
            dot->set_valign(Gtk::Align::CENTER);
            row_box->append(*dot);
        }
        auto* row = Gtk::make_managed<Gtk::ListBoxRow>();
        row->set_child(*row_box);
        row->set_data("thread_id", new std::string(t.value("id", "")),
                      [](void* p) { delete static_cast<std::string*>(p); });
        auto rc = Gtk::GestureClick::create();
        rc->set_button(0);
        rc->signal_pressed().connect(
            [this, rc, t](int, double x, double y) {
                if (rc->get_current_button() == GDK_BUTTON_SECONDARY)
                    show_thread_menu(*rc->get_widget(), t, x, y);
            });
        row->add_controller(rc);
        threads_list_.append(*row);
        if (!current_thread_.empty() && t.value("id", "") == current_thread_)
            threads_list_.select_row(*row);
    };

    for (auto& b : buckets) {
        if (b.items.empty() && !b.custom) continue;  // hide empty smart groups
        int unread_sum = 0;
        for (auto& t : b.items) unread_sum += t.value("unread", 0);
        const bool collapsed = collapsed_groups_.count(b.id) > 0;

        auto* hb = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        hb->set_margin(4);
        auto* arrow = Gtk::make_managed<Gtk::Label>(collapsed ? "\u25B8" : "\u25BE");
        hb->append(*arrow);
        auto* name = Gtk::make_managed<Gtk::Label>(b.name);
        name->add_css_class("hv-group-header");
        name->set_halign(Gtk::Align::START);
        name->set_hexpand(true);
        name->set_ellipsize(Pango::EllipsizeMode::END);
        hb->append(*name);
        std::string meta = std::to_string(b.items.size());
        if (unread_sum > 0) meta += " \u00B7 " + std::to_string(unread_sum) + " new";
        auto* meta_lbl = Gtk::make_managed<Gtk::Label>(meta);
        meta_lbl->add_css_class("hv-group-meta");
        hb->append(*meta_lbl);
        auto* hrow = Gtk::make_managed<Gtk::ListBoxRow>();
        hrow->set_child(*hb);
        hrow->set_activatable(false);
        hrow->set_selectable(false);
        const std::string gid = b.id, gname = b.name;
        const bool is_custom = b.custom;
        auto click = Gtk::GestureClick::create();
        click->set_button(0);
        click->signal_pressed().connect(
            [this, click, gid, gname, is_custom](int, double x, double y) {
                if (click->get_current_button() == GDK_BUTTON_SECONDARY) {
                    if (is_custom)
                        show_group_menu(*click->get_widget(), gid, gname, x, y);
                    return;
                }
                if (collapsed_groups_.count(gid)) collapsed_groups_.erase(gid);
                else collapsed_groups_.insert(gid);
                save_group_ui_state();
                rebuild_thread_list();
            });
        hrow->add_controller(click);
        threads_list_.append(*hrow);
        if (collapsed) continue;

        // Unread first, then recency (hub already orders last_activity desc).
        std::stable_sort(b.items.begin(), b.items.end(),
            [](const json& a, const json& z) {
                return a.value("unread", 0) > z.value("unread", 0);
            });
        for (auto& t : b.items) render_thread_row(t);
    }
    update_thread_title();
}

// ---- Phase 67 helpers ----
static std::filesystem::path group_ui_state_path() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") /
           ".local/share/hivemind/client-ui.json";
}

void HiveWindow::load_group_ui_state() {
    std::ifstream in(group_ui_state_path());
    if (!in) return;
    json j = json::parse(in, nullptr, /*exceptions=*/false);
    if (j.is_discarded()) return;
    for (auto& g : j.value("collapsed_groups", json::array()))
        if (g.is_string()) collapsed_groups_.insert(g.get<std::string>());
    if (j.contains("bucket_overrides") && j["bucket_overrides"].is_object())
        for (auto& [tid, bid] : j["bucket_overrides"].items())
            if (bid.is_string())
                thread_bucket_overrides_[tid] = bid.get<std::string>();
}

void HiveWindow::save_group_ui_state() const {
    std::error_code ec;
    std::filesystem::create_directories(group_ui_state_path().parent_path(), ec);
    json arr = json::array();
    for (auto& g : collapsed_groups_) arr.push_back(g);
    json overrides = json::object();
    for (auto& [tid, bid] : thread_bucket_overrides_) overrides[tid] = bid;
    std::ofstream out(group_ui_state_path());
    out << json{{"collapsed_groups", arr},
                {"bucket_overrides", overrides}}.dump(2);
}

// Effective bucket for a thread: hub membership wins (other clients
// see it too), then the client-local override, then the smart default.
std::string HiveWindow::thread_bucket_id(const json& t) const {
    if (t.contains("group_id") && t["group_id"].is_string()) {
        const std::string gid = t["group_id"].get<std::string>();
        if (!gid.empty()) return gid;
    }
    const auto it = thread_bucket_overrides_.find(t.value("id", ""));
    if (it != thread_bucket_overrides_.end()) return it->second;
    return thread_smart_bucket(t);
}

void HiveWindow::move_thread_to(const std::string& thread_id,
                                const std::string& group_id) {
    // "smart:…" targets are client-local: pin the override here and
    // CLEAR the hub membership so this client and every other surface
    // agree. Custom group ids (and "" = smart default) persist
    // hub-side; both also drop a stale local override.
    const bool smart = group_id.rfind("smart:", 0) == 0;
    if (smart)
        thread_bucket_overrides_[thread_id] = group_id;
    else
        thread_bucket_overrides_.erase(thread_id);
    save_group_ui_state();
    rebuild_thread_list();   // immediate feedback, no poll wait
    run_async([this, async = async_, thread_id, smart, group_id] {
        try {
            async->api.set_thread_group(thread_id, smart ? "" : group_id);
        } catch (...) {}
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async] { if (alive_) refresh_all(); });
    });
}

void HiveWindow::show_group_name_dialog(const std::string& title,
                                        const std::string& initial,
                                        const std::string& group_id,
                                        const std::string& move_thread_id) {
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title(title);
    install_dialog_titlebar(*dialog, title);
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    auto* ok = dialog->add_button(
        group_id.empty() ? "Create" : "Rename", Gtk::ResponseType::OK);
    ok->add_css_class("suggested-action");
    auto* entry = Gtk::make_managed<Gtk::Entry>();
    entry->set_text(initial);
    entry->set_margin(18);
    entry->set_width_chars(28);
    entry->set_activates_default(true);
    dialog->get_content_area()->append(*entry);
    dialog->signal_response().connect(
        [this, dialog, entry, group_id, move_thread_id](int r) {
            const std::string name = entry->get_text();
            dialog->destroy();
            if (r != Gtk::ResponseType::OK || name.empty()) return;
            run_async([this, async = async_, name, group_id, move_thread_id] {
                try {
                    if (group_id.empty()) {
                        const std::string gid = async->api.create_thread_group(name);
                        if (!move_thread_id.empty())
                            async->api.set_thread_group(move_thread_id, gid);
                    } else {
                        async->api.rename_thread_group(group_id, name);
                    }
                } catch (...) {}
                std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back([this, async] { if (alive_) refresh_all(); });
            });
        });
    dialog->present();
}

void HiveWindow::show_group_menu(Gtk::Widget& anchor,
                                 const std::string& group_id,
                                 const std::string& group_name,
                                 double x, double y) {
    auto* pop = Gtk::make_managed<Gtk::Popover>();
    pop->set_has_arrow(false);
    pop->set_autohide(true);
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    box->set_margin(4);
    auto mk = [&](const char* label, const char* css,
                  std::function<void()> fn) {
        auto* b = Gtk::make_managed<Gtk::Button>(label);
        b->set_has_frame(false);
        b->add_css_class("hv-menu-item");
        if (css) b->add_css_class(css);
        b->signal_clicked().connect([pop, fn = std::move(fn)] {
            pop->popdown();
            fn();
        });
        box->append(*b);
    };
    mk("\u270F Rename group\u2026", nullptr,
       [this, group_id, group_name] {
           show_group_name_dialog("Rename group", group_name, group_id, "");
       });
    // Members revert to their smart groups hub-side.
    mk("\U0001F5D1 Delete group", "destructive-action",
       [this, group_id] {
           run_async([this, async = async_, group_id] {
               try { async->api.delete_thread_group(group_id); } catch (...) {}
               std::lock_guard<std::mutex> lk(async->queue_m);
               async->done_queue.push_back([this, async] { if (alive_) refresh_all(); });
           });
       });
    pop->set_child(*box);
    pop->set_parent(anchor);
    Gdk::Rectangle rect((int)x, (int)y, 1, 1);
    pop->set_pointing_to(rect);
    pop->signal_closed().connect([pop] { pop->unparent(); });
    pop->popup();
}

void HiveWindow::update_thread_title() {
    if (current_thread_.empty()) { thread_title_.set_text(""); return; }
    for (auto& t : threads_) {
        if (t.value("id", "") != current_thread_) continue;
        std::string title = t.value("title", "");
        if (title.empty())
            for (auto& id : t.value("agent_ids", json::array())) {
                if (!title.empty()) title += ", ";
                title += agent_name_of(agents_, id.get<std::string>());
            }
        thread_title_.set_text("\U0001F4AC " + title);
        return;
    }
    thread_title_.set_text("");
}

// Phase 52: live streaming bubble. The activity poll already delivers
// turns[].partial (the agent's running commentary between tool calls) —
// render the first active turn's partial as an ephemeral agent-styled
// bubble at the bottom of the chat. Removed when the turn ends; the
// stored final message then appears via the normal fetch.
void HiveWindow::update_live_bubble(const nlohmann::json& turns) {
    std::string agent_id, agent_name, partial;
    for (auto& t : turns) {
        if (t.value("done", true)) continue;
        agent_id   = t.value("agent_id", "");
        agent_name = t.value("agent_name", "?");
        partial    = strip_tool_transcript(t.value("partial", ""));
        if (!partial.empty()) break;
        agent_id.clear(); agent_name.clear(); partial.clear();
    }

    if (partial.empty()) {
        if (live_row_) {
            messages_box_.remove(*live_row_);
        live_row_ = nullptr;
        live_label_ = nullptr;
        live_agent_key_.clear();
        }
        return;
        }

        // A different agent's turn took over: rebuild the row identity.
        if (live_row_ && live_agent_key_ != agent_id) {
        messages_box_.remove(*live_row_);
        live_row_ = nullptr;
        live_label_ = nullptr;
        }

        if (!live_row_) {
        live_row_ = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL);
        live_row_->add_css_class("hv-msg-agent");
        live_row_->add_css_class("hv-msg-live");
        std::string avatar;
        for (auto& a : agents_)
        if (a.value("name", "") == agent_name) {
        avatar = a.value("avatar", "");
        break;
        }
        live_row_->append(*make_avatar(agent_name, false, AVATAR_LOGICAL,
        avatar));
        auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
        box->set_hexpand(true);
        auto* header = Gtk::make_managed<Gtk::Label>(agent_name + " — live");
        header->add_css_class("hv-sender");
        header->set_halign(Gtk::Align::START);
        box->append(*header);
        live_label_ = Gtk::make_managed<Gtk::Label>();
        live_label_->set_wrap(true);
        live_label_->set_selectable(true);
        live_label_->set_halign(Gtk::Align::START);
        live_label_->set_xalign(0);
        box->append(*live_label_);
        live_row_->append(*box);
        messages_box_.append(*live_row_);
        live_agent_key_ = agent_id;
        }
        live_label_->set_text(partial + " \u258C");
        }

void HiveWindow::speak_agent_message(const std::string& sender_id,
                                     const std::string& sender_label,
                                     const std::string& body,
                                     Gtk::Button* button) {
    // The active bubble's button is a Stop button, not a replay request.
    if (button && chat_speak_button_ == button) {
        stop_agent_message_speech();
        return;
    }
    const auto chunks = speech::toSpeechChunks(body);
    if (chunks.empty()) return;

    // A different bubble takes over: silence the old message and restore its
    // Play icon before showing Stop on the new one.
    stop_agent_message_speech();
    ensure_chat_tts();
    chat_speak_button_ = button;
    chat_speak_sender_label_ = sender_label;
    if (button) {
        button->set_label("\u23F9");
        button->set_tooltip_text("Stop reading " + sender_label + "'s message");
        set_accessible_button_label(*button, "Stop reading " + sender_label +
                                    "'s message aloud");
    }

    const std::string voice = voice_prefs_.voiceFor(sender_id);
    chat_tts_->applyVoice(voice);
    chat_tts_->applyModel(voice_prefs_.ttsModel());
    std::fprintf(stderr,
                 "hive-client: chat tts sender=%s voice=%s chunks=%zu\n",
                 sender_label.c_str(),
                 voice.empty() ? "<default>" : voice.c_str(), chunks.size());
    for (const auto& chunk : chunks) chat_tts_->speakQueued(chunk);
}

void HiveWindow::reset_agent_message_speak_button() {
    auto* button = chat_speak_button_;
    chat_speak_button_ = nullptr;
    if (button) {
        button->set_label("\u25B6");
        button->set_tooltip_text("Read " + chat_speak_sender_label_ +
                                 "'s message with ChimpFlow");
        set_accessible_button_label(*button, "Read " + chat_speak_sender_label_ +
                                    "'s message aloud");
    }
    chat_speak_sender_label_.clear();
}

void HiveWindow::stop_agent_message_speech() {
    chat_speech_generation_.fetch_add(1);
    reset_agent_message_speak_button();
    if (chat_tts_) chat_tts_->stop();
}

void HiveWindow::ensure_chat_tts() {
    if (!chat_audio_) {
        chat_audio_ = std::make_unique<hv::AudioPlayback>();
        chat_audio_->start();
    }
    if (!chat_tts_) {
        chat_tts_ = std::make_unique<hv::TtsEngine>(
            *chat_audio_, voice_prefs_.chimpflowUrl(),
            voice_prefs_.chimpflowKey());
        chat_tts_->onQueueEmpty =
            [this, weak_ui = std::weak_ptr<int>(ui_lifetime_token_)] {
                const auto generation = chat_speech_generation_.load();
                Glib::signal_idle().connect_once([this, weak_ui, generation] {
                    if (weak_ui.expired() || !alive_ ||
                        generation != chat_speech_generation_.load()) return;
                    reset_agent_message_speak_button();
                });
            };
    }
}

        // Phase 55: row construction extracted so history page-back can PREPEND
        // older bubbles as well as append new ones. Returns nullptr when there
        // is nothing to show (pure tool transcript). Caller owns placement and
        // rendered_ bookkeeping.
        Gtk::Widget* HiveWindow::build_message_row(const std::string& sender_kind,
        const std::string& sender_id,
        const std::string& sender_label,
        const std::string& body,
        const std::string& created_at,
        const nlohmann::json& attachments,
        const nlohmann::json& stats) {
        // Raw transcript to debug log when HIVEMIND_DEBUG=1
        static const bool debug = std::getenv("HIVEMIND_DEBUG") != nullptr;
        if (debug) {
        namespace fs = std::filesystem;
        fs::path dir = fs::path{std::getenv("HOME") ? std::getenv("HOME") : "."}
        / ".local" / "share" / "hivemind";
        std::error_code ec;
        fs::create_directories(dir, ec);
        std::ofstream f{dir / "client-raw.log", std::ios::app};
        f << "[" << created_at << "] " << sender_kind << "/" << sender_label
        << "\n" << body << "\n\n";
        }

        // Older thread history still holds raw hive-brain transcripts (pre-fix
        // server posted those); new messages arrive clean. Filter defensively.
        const std::string clean = sender_kind == "agent" ? strip_tool_transcript(body) : body;
        if (!has_visible_message_content(clean, attachments))
        return nullptr;   // pure tool-call transcript — nothing to show

        // System messages stay minimal: centered dim line, no avatar.
        if (sender_kind != "user" && sender_kind != "agent") {
        if (clean.empty()) return nullptr;
        auto* sys = Gtk::make_managed<Gtk::Label>(clean);
        sys->add_css_class("hv-msg-system");
        sys->set_wrap(true);
        sys->set_selectable(true);
        return sys;
        }

        // Bubble row: avatar | (name + time / content)
        auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL);
        row->add_css_class(sender_kind == "user" ? "hv-msg-user" : "hv-msg-agent");
        std::string sender_avatar;
        if (sender_kind == "agent")
        for (auto& a : agents_)
        if (a.value("name", "") == sender_label) {
        sender_avatar = a.value("avatar", "");
        break;
        }
        row->append(*make_avatar(sender_label, sender_kind == "user",
        AVATAR_LOGICAL,
        sender_kind == "user" ? user_avatar_ : sender_avatar));

        auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
        box->set_hexpand(true);
        auto* header = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL);
        auto* who = Gtk::make_managed<Gtk::Label>(sender_label);
        who->set_halign(Gtk::Align::START);
        who->add_css_class("hv-name");
        who->add_css_class(sender_kind == "user"
        ? "hv-name-user"
        : "hv-name-" + std::to_string(palette_index(sender_label)));
        header->append(*who);
        std::string when = format_msg_time(created_at);
        if (!when.empty()) {
        auto* time = Gtk::make_managed<Gtk::Label>(when);
        time->set_halign(Gtk::Align::END);
        time->set_hexpand(true);
        time->add_css_class("hv-time");
        header->append(*time);
        }
        box->append(*header);

        for (auto& seg : split_segments(clean)) {
        auto* text = Gtk::make_managed<Gtk::Label>();
        text->set_halign(Gtk::Align::START);
        text->set_wrap(true);
        text->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        text->set_selectable(true);
        text->set_xalign(0);
        if (seg.code) {
        text->set_text(seg.text);
        text->add_css_class("hv-code");
        } else {
        text->set_markup(prose_to_markup(seg.text));
        }
        box->append(*text);
        }

        // Phase 64: per-turn stats footer on agent bubbles — context usage,
        // prompt-cache hits and iteration count for the turn that produced
        // this message. Small dim line, same style class as the timestamp.
        if (sender_kind == "agent" && stats.is_object() && !stats.empty()) {
        const int total   = stats.value("total_tokens", 0);
        const int maxctx  = stats.value("max_context_size", 0);
        const int cached  = stats.value("cached_tokens", 0);
        const int iters   = stats.value("iterations", 0);
        const int comp    = stats.value("completion_tokens", 0);
        if (total > 0) {
        const double pct =
        maxctx > 0 ? (100.0 * total / maxctx) : 0.0;
        std::ostringstream line;
        if (maxctx > 0)
            line << "ctx " << (stats.value("estimated", false) ? "~" : "") << total << "/" << maxctx
                 << " (" << std::fixed << std::setprecision(1) << pct << "%)";
        else line << total << " tokens";
        if (stats.contains("completion_tokens")) line << " · +" << comp << " out";
        if (cached > 0) line << " · cache " << cached;
        if (iters > 0) line << " · " << iters << " iter" << (iters == 1 ? "" : "s");
        auto* foot = Gtk::make_managed<Gtk::Label>(line.str());
        foot->set_halign(Gtk::Align::START);
        foot->add_css_class("hv-time");   // reuse the dim small style
        foot->set_selectable(true);
        box->append(*foot);
        }
        }

        // Phase 18 + 34: attachments. Images render inline (downloaded via
        // the API into the client cache — host_path is the SERVER's path and
        // is wrong cross-machine); other files keep the Phase 18 chips.
        if (attachments.is_array() && !attachments.empty()) {
        auto* chips = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 4);
        bool any_chip = false;
        for (auto& a : attachments) {
        const std::string name = a.value("name", "file");
        std::string ext = std::filesystem::path(name).extension().string();
        for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
        ext == ".gif" || ext == ".webp") {
        auto* holder = Gtk::make_managed<Gtk::Box>(
        Gtk::Orientation::VERTICAL, 4);
        box->append(*holder);
        load_image_attachment(holder, a);
        add_download_button(box, a, current_thread_, false);
        continue;
        }
        if (ext == ".mp4" || ext == ".mkv" || ext == ".webm" ||
        ext == ".mov" || ext == ".avi" || ext == ".m4v") {
        auto* holder = Gtk::make_managed<Gtk::Box>(
        Gtk::Orientation::VERTICAL, 4);
        box->append(*holder);
        load_video_attachment(holder, a);
        auto* actions = Gtk::make_managed<Gtk::Box>(
        Gtk::Orientation::HORIZONTAL, 8);
        actions->set_halign(Gtk::Align::CENTER);
        box->append(*actions);
        add_download_button(actions, a, current_thread_, false);
        auto* external = Gtk::make_managed<Gtk::Button>(
        "↗ External player");
        external->add_css_class("flat");
        external->add_css_class("hv-dl");
        external->set_tooltip_text("Open " + name +
        " in the desktop's default video player");
        const std::string tid = current_thread_;
        external->signal_clicked().connect([this, a, tid, external] {
        open_file_attachment(external, a, tid);
        });
        actions->append(*external);
        continue;
        }
        if (ext == ".mp3" || ext == ".flac" || ext == ".wav" ||
        ext == ".ogg" || ext == ".oga" || ext == ".m4a" ||
        ext == ".aac" || ext == ".opus" || ext == ".wma") {
        auto* holder = Gtk::make_managed<Gtk::Box>(
        Gtk::Orientation::VERTICAL, 4);
        box->append(*holder);
        load_audio_attachment(holder, a);
        add_download_button(box, a, current_thread_, false);
        continue;
        }
        // 2026-09-17: the old chip opened file://host_path — the
        // WORKER's path, meaningless on this machine, and empty for
        // agent-originated records (no click handler at all → dead
        // button). Download via the hub API instead, same as images.
        std::string chip_label = "📎 " + name;
        const int attachment_size = a.value("size", 0);
        if (attachment_size > 0)
        chip_label += " · " + format_file_size(
        static_cast<std::uint64_t>(attachment_size));
        auto* chip = Gtk::make_managed<Gtk::Button>(chip_label);
        chip->add_css_class("flat");
        chip->set_tooltip_text("Download " + name);
        const std::string tid = current_thread_;
        chip->signal_clicked().connect([this, a, tid, chip] {
        open_file_attachment(chip, a, tid);
        });
        chips->append(*chip);
        add_download_button(chips, a, tid, true);
        any_chip = true;
        }
        if (any_chip) box->append(*chips);
        }

        // Full-message narration for agent bubbles only.
        // Capture the exact stored body + sender id: later live bubbles or
        // thread switches cannot change what this button reads or whose
        // configured ChimpFlow voice it uses.
        if (sender_kind == "agent" && !speech::forSpeech(clean).empty()) {
        auto* play = Gtk::make_managed<Gtk::Button>("\u25B6");
        play->set_halign(Gtk::Align::END);
        play->set_margin_top(2);
        play->add_css_class("flat");
        play->add_css_class("hv-msg-speak");
        play->set_tooltip_text("Read " + sender_label +
                               "'s message with ChimpFlow");
        set_accessible_button_label(*play, "Read " + sender_label +
                                    "'s message aloud");
        play->signal_clicked().connect(
            [this, play, sender_id, sender_label, clean] {
                speak_agent_message(sender_id, sender_label, clean, play);
            });
        play->signal_destroy().connect([this, play] {
            if (chat_speak_button_ != play) return;
            chat_speak_button_ = nullptr;
            chat_speak_sender_label_.clear();
            // Never leave speech playing with no visible way to stop it.
            if (alive_) stop_agent_message_speech();
        });
        box->append(*play);
        }
        row->append(*box);
        return row;
        }

        // ── Phase 55: history page-back ───────────────────────────────────────
        // The "load earlier…" affordance sits at the top of the message list
        // while the hub reports older messages beyond the current window.
        void HiveWindow::update_load_earlier_row() {
        if (has_more_history_) {
        if (!load_earlier_btn_) {
        load_earlier_btn_ =
        Gtk::make_managed<Gtk::Button>("\u2B06 load earlier messages\u2026");
        load_earlier_btn_->add_css_class("flat");
        load_earlier_btn_->add_css_class("hv-time");
        load_earlier_btn_->signal_clicked().connect(
        [this] { load_earlier(); });
        messages_box_.prepend(*load_earlier_btn_);
        }
        load_earlier_btn_->set_sensitive(!loading_earlier_);
        } else if (load_earlier_btn_) {
        messages_box_.remove(*load_earlier_btn_);
        load_earlier_btn_ = nullptr;
        }
        }

        void HiveWindow::load_earlier() {
        if (current_thread_.empty() || oldest_message_id_.empty() ||
        loading_earlier_ || !has_more_history_)
        return;
        loading_earlier_ = true;
        if (load_earlier_btn_) load_earlier_btn_->set_sensitive(false);
        const std::string tid = current_thread_;
        const std::string before = oldest_message_id_;
        run_async([this, async = async_, tid, before] {
        json msgs = async->api.list_messages_before(tid, before);
        {
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, tid, msgs] {
        loading_earlier_ = false;
                if (!alive_ || tid != current_thread_) return;
                auto arr = msgs.value("messages", json::array());
                // Detach the button first: the page's bubbles prepend
                // ABOVE the previous oldest, then the button returns to
                // the very top (still more) or is gone (reached the start).
                auto* btn = load_earlier_btn_;
                if (btn) messages_box_.remove(*btn);
                // Transcript bookkeeping stays chronological — collect
                // the page ASC and splice at the front.
                std::vector<nlohmann::json> page_records;
                for (const auto& m : arr)
                    page_records.push_back(
                        {{"sender_kind", m.value("sender_kind", "")},
                         {"sender_label", ""},
                         {"body", m.value("body", "")},
                         {"created_at", m.value("created_at", "")},
                         {"attachments", m.value("attachments",
                                                 nlohmann::json::array())},
                         {"stats", m.value("stats",
                                           nlohmann::json::object())}});
                rendered_.insert(rendered_.begin(),
                                 page_records.begin(), page_records.end());
                // Prepend in REVERSE page order so the final on-screen
                // order is chronological.
                for (auto it = arr.rbegin(); it != arr.rend(); ++it) {
                    const auto& m = *it;
                    const std::string mid = m.value("id", "");
                    if (!mid.empty() &&
                        !rendered_msg_ids_.insert(mid).second)
                        continue;
                    const std::string sk = m.value("sender_kind", "");
                    if (auto* w = build_message_row(
                            sk,
                            m.value("sender_id", ""),
                            sk == "agent"
                                ? agent_name_of(agents_,
                                                m.value("sender_id", ""))
                                : (sk == "user" ? user_label() : "system"),
                            m.value("body", ""),
                            m.value("created_at", ""),
                            m.value("attachments", nlohmann::json::array()),
                            m.value("stats", nlohmann::json::object())))
                        messages_box_.prepend(*w);
                }
                if (!arr.empty())
                    oldest_message_id_ =
                        arr.front().value("id", oldest_message_id_);
                has_more_history_ = msgs.value("has_more", false);
                if (btn) {   // restore on top; update_ decides visibility
                    messages_box_.prepend(*btn);
                    load_earlier_btn_ = btn;
                }
                update_load_earlier_row();
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::append_message_bubble(const std::string& sender_kind,
                                       const std::string& sender_id,
                                       const std::string& sender_label,
                                       const std::string& body,
                                       const std::string& created_at,
                                       const nlohmann::json& attachments,
                                       const nlohmann::json& stats) {
    rendered_.push_back({{"sender_kind", sender_kind},
                         {"sender_label", sender_label},
                         {"body", body},
                         {"created_at", created_at},
                         {"attachments", attachments},
                         {"stats", stats}});
    if (auto* w = build_message_row(sender_kind, sender_id, sender_label, body,
                                    created_at, attachments, stats))
        messages_box_.append(*w);
}

// ── Phase 34: inline image attachments ──────────────────────────────────────

void HiveWindow::show_image_picture(Gtk::Box* holder,
                                    const std::string& file,
                                    const std::string& caption) {
    auto tex = Gdk::Texture::create_from_filename(file);
    if (!tex) {
        auto* err = Gtk::make_managed<Gtk::Label>(
            "⚠ could not load image " + file);
        err->add_css_class("hv-time");
        holder->append(*err);
        return;
    }
    // Scale to fit a 480px box, preserving aspect.
    int w = tex->get_width(), h = tex->get_height();
    const double scale =
        std::min({1.0, 480.0 / std::max(1, w), 480.0 / std::max(1, h)});
    w = (int)std::lround(w * scale);
    h = (int)std::lround(h * scale);

    auto* pic = Gtk::make_managed<Gtk::Picture>();
    pic->set_paintable(tex);
    pic->set_content_fit(Gtk::ContentFit::CONTAIN);
    pic->set_size_request(w, h);
    auto* btn = Gtk::make_managed<Gtk::Button>();
    btn->set_child(*pic);
    btn->add_css_class("flat");
    btn->set_halign(Gtk::Align::START);
    btn->set_tooltip_text(file);
    set_accessible_label(*btn, "Open image " +
        (caption.empty() ? std::filesystem::path(file).filename().string()
                         : caption));
    btn->signal_clicked().connect([file] {
        Gio::AppInfo::launch_default_for_uri("file://" + file);
    });
    holder->append(*btn);
    if (!caption.empty()) {
        auto* cap = Gtk::make_managed<Gtk::Label>(caption);
        cap->add_css_class("hv-time");
        cap->set_halign(Gtk::Align::START);
        cap->set_wrap(true);
        cap->set_selectable(true);
        holder->append(*cap);
    }
}

void HiveWindow::load_image_attachment(Gtk::Box* holder,
                                       const nlohmann::json& att) {
    namespace fs = std::filesystem;
    const std::string name    = att.value("name", "image");
    const std::string caption = att.value("caption", "");
    // Phase 35: agent-originated records carry the producing worker —
    // without it pick_worker guesses (breaks multi-worker downloads).
    const std::string worker  = att.value("worker", "");
    // Server-provided path is container-style "/workspace/<rel>"; the
    // download endpoint wants the workspace-relative form.
    std::string rel = att.value("path", "");
    if (rel.rfind("/workspace/", 0) == 0) rel.erase(0, 11);
    if (rel.empty())
        rel = "attachments/" + current_thread_ + "/" + name;

    const fs::path cache =
        fs::path(Glib::get_user_cache_dir()) / "hivemind-client" /
        "attachments" / current_thread_ / name;

    // Cache hit → render immediately.
    std::error_code ec;
    if (fs::is_regular_file(cache, ec) && fs::file_size(cache, ec) > 0) {
        show_image_picture(holder, cache.string(), caption);
        return;
    }

    auto* ph = Gtk::make_managed<Gtk::Label>("⏳ " + name + " — loading…");
    ph->add_css_class("hv-time");
    ph->set_halign(Gtk::Align::START);
    holder->append(*ph);

    const std::string key = cache.string();
    if (!image_downloads_.insert(key).second)
        return;   // already downloading (re-render)

    // Widget-lifetime guard: if the bubble is destroyed (thread switch,
    // theme re-render) before the download lands, the completion no-ops.
    auto weak = std::make_shared<Gtk::Box*>(holder);
    holder->signal_destroy().connect([weak] { *weak = nullptr; });

    const std::string tid = current_thread_;
    run_async([this, async = async_, rel, worker, key, tid, caption, weak] {
        std::string err;
        try {
            std::string bytes =
                async->api.download("/api/files/download?path=" +
                              ApiClient::url_encode(rel) +
                              (worker.empty() ? "" :
                               "&worker=" + ApiClient::url_encode(worker)));
            std::error_code ecw;
            fs::create_directories(fs::path(key).parent_path(), ecw);
            // .part + rename: never leave a truncated file at the final
            // cache path (see download_to_cache).
            const std::string part = key + ".part";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                out.write(bytes.data(), (std::streamsize)bytes.size());
                out.close();
                if (!out || bytes.empty()) err = "write failed";
            }
            if (err.empty()) {
                fs::rename(part, key, ecw);
                if (ecw) { fs::remove(part, ecw); err = "cache rename failed"; }
            } else {
                std::error_code ecrm;
                fs::remove(part, ecrm);
            }
        } catch (const std::exception& e) {
            err = e.what();
        }
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, key, tid, caption, weak, err] {
            image_downloads_.erase(key);
            if (!alive_ || !*weak || tid != current_thread_) return;
            // Swap the placeholder for the picture (or an error note).
            while (auto* child = (*weak)->get_first_child())
                (*weak)->remove(*child);
            if (err.empty()) {
                show_image_picture(*weak, key, caption);
            } else {
                auto* el = Gtk::make_managed<Gtk::Label>(
                    "⚠ image unavailable: " + err);
                el->add_css_class("hv-time");
                el->set_halign(Gtk::Align::START);
                (*weak)->append(*el);
            }
        });
    });
}

namespace {

/// Resolve an attachment record to its workspace-relative path, the
/// producing worker, and the client-side cache file (shared by the image
/// path, the generic-file chip, and the UiApi download hook).
void resolve_attachment(const nlohmann::json& att, const std::string& tid,
                        std::string& rel, std::string& worker,
                        std::filesystem::path& cache) {
    const std::string name = att.value("name", "file");
    worker = att.value("worker", "");
    rel = att.value("path", "");
    if (rel.rfind("/workspace/", 0) == 0) rel.erase(0, 11);
    if (rel.empty()) rel = "attachments/" + tid + "/" + name;
    cache = std::filesystem::path(Glib::get_user_cache_dir()) /
            "hivemind-client" / "attachments" / tid / name;
}

/// Blocking download via the hub API into the client cache.
/// Returns "" on success, the error otherwise. Call OFF the GTK thread.
std::string download_to_cache(ApiClient& api, const std::string& rel,
                              const std::string& worker,
                              const std::filesystem::path& cache) {
    namespace fs = std::filesystem;
    try {
        std::string bytes = api.download(
            "/api/files/download?path=" + ApiClient::url_encode(rel) +
            (worker.empty() ? "" :
             "&worker=" + ApiClient::url_encode(worker)));
        std::error_code ec;
        fs::create_directories(cache.parent_path(), ec);
        // 2026-10-19: write to a .part file and rename on success — a
        // crash/interrupt mid-download used to leave a truncated file at
        // the final path, and the size>0 cache check then served the
        // corrupt copy forever. (Bob's FLAC thread crash did exactly
        // this to three files.)
        const fs::path part = cache.string() + ".part";
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), (std::streamsize)bytes.size());
            if (!out || bytes.empty()) {
                out.close();
                fs::remove(part, ec);
                return "write failed";
            }
        }
        fs::rename(part, cache, ec);
        if (ec) {
            fs::remove(part, ec);
            return "cache rename failed";
        }
        return "";
    } catch (const std::exception& e) {
        return e.what();
    }
}

} // namespace

void HiveWindow::open_file_attachment(Gtk::Button* chip,
                                      const nlohmann::json& att,
                                      const std::string& tid) {
    namespace fs = std::filesystem;
    std::string rel, worker;
    fs::path cache;
    resolve_attachment(att, tid, rel, worker, cache);
    const std::string name = att.value("name", "file");

    std::error_code ec;
    if (fs::is_regular_file(cache, ec) && fs::file_size(cache, ec) > 0) {
        Gio::AppInfo::launch_default_for_uri("file://" + cache.string());
        return;
    }
    chip->set_sensitive(false);
    chip->set_label("\u23F3 " + name);   // hourglass while downloading
    set_status("Downloading " + name + "\u2026");
    auto weak = std::make_shared<Gtk::Button*>(chip);
    chip->signal_destroy().connect([weak] { *weak = nullptr; });
    const std::string cache_s = cache.string();
    run_async([this, async = async_, rel, worker, cache, cache_s, name, weak] {
        const std::string err = download_to_cache(api_, rel, worker, cache);
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, cache_s, name, weak, err] {
            if (!alive_) return;
            if (*weak) {
                (*weak)->set_sensitive(true);
                (*weak)->set_label("\U0001F4CE " + name);
            }
            if (err.empty()) {
                set_status("Downloaded " + name);
                Gio::AppInfo::launch_default_for_uri("file://" + cache_s);
            } else {
                set_status("Download failed: " + err);
            }
        });
        async->dispatcher.emit();
    });
}

void HiveWindow::add_download_button(Gtk::Box* parent,
                                     const nlohmann::json& att,
                                     const std::string& tid,
                                     bool icon_only) {
    const std::string name = att.value("name", "file");
    // ⬇ — icon-only on chip rows (the chip already shows the name),
    // labelled under media cards.
    auto* btn = Gtk::make_managed<Gtk::Button>(
        icon_only ? "\u2B07" : "\u2B07 Download");
    btn->add_css_class("flat");
    btn->add_css_class("hv-dl");
    btn->set_halign(Gtk::Align::START);
    btn->set_tooltip_text("Save " + name + " to Downloads");
    set_accessible_label(*btn, "Save " + name + " to Downloads");
    btn->signal_clicked().connect([this, att, tid, btn] {
        download_attachment(btn, att, tid);
    });
    parent->append(*btn);
}

void HiveWindow::download_attachment(Gtk::Button* btn,
                                     const nlohmann::json& att,
                                     const std::string& tid) {
    namespace fs = std::filesystem;
    std::string rel, worker;
    fs::path cache;
    resolve_attachment(att, tid, rel, worker, cache);
    const std::string name = att.value("name", "file");

    // Destination: the user's real Downloads folder, unique-ified so a
    // re-download never clobbers an earlier one (same -N rule as the
    // worker's attachment staging).
    std::string dls = Glib::get_user_special_dir(Glib::UserDirectory::DOWNLOAD);
    if (dls.empty()) dls = Glib::get_home_dir() + "/Downloads";
    fs::path dest = fs::path(dls) / name;
    std::error_code ec;
    const std::string stem = dest.stem().string();
    const std::string ext  = dest.extension().string();
    for (int i = 2; fs::exists(dest, ec); ++i)
        dest = dest.parent_path() / (stem + "-" + std::to_string(i) + ext);
    ec.clear();

    btn->set_sensitive(false);
    set_status("Saving " + name + " to Downloads\u2026");
    auto weak = std::make_shared<Gtk::Button*>(btn);
    btn->signal_destroy().connect([weak] { *weak = nullptr; });
    const std::string dest_s = dest.string();
    run_async([this, async = async_, rel, worker, cache, dest, dest_s, name, weak] {
        std::string err;
        std::error_code ec;
        if (!(fs::is_regular_file(cache, ec) &&
              fs::file_size(cache, ec) > 0))
            err = download_to_cache(api_, rel, worker, cache);
        if (err.empty()) {
            fs::copy_file(cache, dest, ec);
            if (ec) err = ec.message();
        }
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, dest_s, name, weak, err] {
            if (!alive_) return;
            if (*weak) (*weak)->set_sensitive(true);
            set_status(err.empty() ? "Saved " + dest_s
                                   : "Download failed: " + err);
        });
        async->dispatcher.emit();
    });
}

nlohmann::json HiveWindow::ui_download_attachment(const std::string& name) {
    // UiApi thread: find the record on the GTK thread, then block on the
    // download HERE (never network on the GTK thread).
    auto found = invoke_on_ui([this, name] {
        for (auto it = rendered_.rbegin(); it != rendered_.rend(); ++it)
            if ((*it)["attachments"].is_array())
                for (auto& a : (*it)["attachments"])
                    if (a.value("name", "") == name)
                        return nlohmann::json{{"att", a},
                                              {"tid", current_thread_}};
        return nlohmann::json{{"error", "no attachment named: " + name}};
    });
    if (found.contains("error")) return found;
    std::string rel, worker;
    std::filesystem::path cache;
    resolve_attachment(found["att"], found.value("tid", ""), rel, worker,
                       cache);
    const std::string err = download_to_cache(api_, rel, worker, cache);
    if (!err.empty()) return nlohmann::json{{"error", err}};
    return nlohmann::json{{"cache", cache.string()},
                          {"rel", rel},
                          {"size", std::filesystem::file_size(cache)}};
}

nlohmann::json HiveWindow::ui_play_attachment(const std::string& name) {
    return invoke_on_ui([this, name] {
        const std::string tooltip = "Play " + name;
        std::function<Gtk::Button*(Gtk::Widget*)> find =
            [&](Gtk::Widget* widget) -> Gtk::Button* {
                if (!widget) return nullptr;
                auto* button = dynamic_cast<Gtk::Button*>(widget);
                if (button && button->get_tooltip_text() == tooltip) return button;
                for (auto* child = widget->get_first_child(); child;
                     child = child->get_next_sibling()) {
                    if (auto* hit = find(child)) return hit;
                }
                return nullptr;
            };
        auto* button = find(&messages_box_);
        if (!button)
            return nlohmann::json{{"error", "no video play button named: " + name}};
        button->activate();
        return nlohmann::json{{"activated", name}};
    });
}

// -- Phase E: video attachments ------------------------------------------
// Same download/cache pattern as images. The paused Gtk::Video has a
// clear red play overlay and never autoplays. External-player and Download
// actions share a centred row below the player.

void HiveWindow::stop_active_video() {
    // Clear the identity first: changing playbin state posts bus messages,
    // and callbacks must not operate on a half-torn-down card.
    auto* stack = active_video_stack_;
    auto* play = active_video_play_;
    active_video_stack_ = nullptr;
    active_video_overlay_ = nullptr;
    active_video_play_ = nullptr;
    active_video_chip_ = nullptr;

    if (active_video_media_) active_video_media_->stop();
    // video_player_ is a NON-MANAGED HiveWindow member. Removing it from a
    // card only unparks it; the persistent playbin and paintable stay alive.
    if (stack && video_player_.get_parent() == stack)
        stack->remove(video_player_);
    if (stack) stack->set_visible_child("poster");
    if (play) play->set_visible(true);
}

void HiveWindow::play_video(Gtk::Stack* stack, Gtk::Overlay* overlay,
                            Gtk::Button* play, Gtk::Button* chip,
                            const std::string& file, const std::string& name) {
    if (!stack || !overlay || !play || !chip) return;
    if (active_video_stack_ == stack && active_video_media_) {
        active_video_media_->toggle_pause();
        play->set_visible(!active_video_media_->playing());
        return;
    }

    // Paused cards are posters. Only the selected card receives the one
    // persistent playbin paintable, so N attachments never create N decoders.
    stop_active_video();
    if (!active_video_media_) {
        active_video_media_ = std::make_unique<GstVideoPlayer>();
        if (!active_video_media_->available()) {
            std::fprintf(stderr, "[hive-client] video unavailable: %s\n",
                         active_video_media_->last_error().c_str());
            active_video_media_.reset();
            if (overlay->get_parent()) overlay->unparent();
            chip->set_visible(true);
            return;
        }
        video_player_.set_paintable(active_video_media_->paintable());
        video_player_.set_content_fit(Gtk::ContentFit::CONTAIN);
        video_player_.set_size_request(640, 360);
        video_player_.set_hexpand(false);
        video_player_.set_vexpand(false);
        video_player_.set_halign(Gtk::Align::CENTER);

        auto click = Gtk::GestureClick::create();
        click->signal_pressed().connect([this](int, double, double) {
            if (!active_video_stack_ || !active_video_media_) return;
            active_video_media_->toggle_pause();
            if (active_video_play_)
                active_video_play_->set_visible(!active_video_media_->playing());
        });
        video_player_.add_controller(click);
        active_video_media_->set_on_eos([this] {
            if (active_video_stack_) stop_active_video();
        });
        active_video_media_->set_on_error([this](const std::string&) {
            auto* failed_overlay = active_video_overlay_;
            auto* failed_chip = active_video_chip_;
            stop_active_video();
            if (failed_overlay && failed_overlay->get_parent())
                failed_overlay->unparent();
            if (failed_chip) failed_chip->set_visible(true);
        });
    }

    if (video_player_.get_parent() == nullptr)
        stack->add(video_player_, "player");
    video_player_.set_tooltip_text(name + "  -  click to play/pause");
    active_video_stack_ = stack;
    active_video_overlay_ = overlay;
    active_video_play_ = play;
    active_video_chip_ = chip;
    stack->set_visible_child("player");
    active_video_media_->play(file);
    play->set_visible(!active_video_media_->playing());
}

void HiveWindow::show_video_widget(Gtk::Box* holder, const std::string& file,
                                   const std::string& name) {
    namespace fs = std::filesystem;
    auto* overlay = Gtk::make_managed<Gtk::Overlay>();
    overlay->set_halign(Gtk::Align::CENTER);
    holder->append(*overlay);

    auto* stack = Gtk::make_managed<Gtk::Stack>();
    auto* poster_view = Gtk::make_managed<Gtk::Picture>();
    poster_view->set_content_fit(Gtk::ContentFit::CONTAIN);
    poster_view->set_size_request(640, 360);
    poster_view->set_halign(Gtk::Align::CENTER);
    poster_view->set_can_target(false);
    stack->add(*poster_view, "poster");
    overlay->set_child(*stack);

    auto* play = Gtk::make_managed<Gtk::Button>("▶");
    play->add_css_class("hv-video-play");
    play->set_halign(Gtk::Align::CENTER);
    play->set_valign(Gtk::Align::CENTER);
    play->set_tooltip_text("Play " + name);
    overlay->add_overlay(*play);

    auto* chip = Gtk::make_managed<Gtk::Button>("attachment: " + name);
    chip->add_css_class("flat");
    chip->set_halign(Gtk::Align::CENTER);
    chip->set_visible(false);
    chip->signal_clicked().connect([file] {
        Gio::AppInfo::launch_default_for_uri("file://" + file);
    });
    holder->append(*chip);

    play->signal_clicked().connect(
        [this, stack, overlay, play, chip, file, name] {
            play_video(stack, overlay, play, chip, file, name);
        });
    stack->signal_destroy().connect([this, stack] {
        if (active_video_stack_ != stack) return;
        active_video_stack_ = nullptr;
        active_video_overlay_ = nullptr;
        active_video_play_ = nullptr;
        active_video_chip_ = nullptr;
        if (active_video_media_) active_video_media_->stop();
        // video_player_ and active_video_media_ deliberately survive as
        // window members, ready for the next card. Only their parent went away.
    });

    const std::string poster = file + ".poster.png";
    auto show_poster = [poster_view](const std::string& png) {
        if (png.empty()) return;
        auto texture = Gdk::Texture::create_from_filename(png);
        if (texture) poster_view->set_paintable(texture);
    };
    std::error_code ec;
    if (fs::is_regular_file(poster, ec) && fs::file_size(poster, ec) > 0) {
        show_poster(poster);
    } else {
        auto weak = std::make_shared<Gtk::Stack*>(stack);
        stack->signal_destroy().connect([weak] { *weak = nullptr; });
        const std::string tid = current_thread_;
        run_async([this, async = async_, file, poster, weak, tid, show_poster] {
            const bool ok = media_player::make_poster(file, poster);
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, poster, weak, tid, ok, show_poster] {
                if (!alive_ || !*weak || tid != current_thread_) return;
                if (ok) show_poster(poster);
            });
            async->dispatcher.emit();
        });
    }
}

void HiveWindow::load_video_attachment(Gtk::Box* holder,
                                       const nlohmann::json& att) {
    namespace fs = std::filesystem;
    const std::string name = att.value("name", "video");
    // Phase 35: carry the producing worker through to the download.
    const std::string worker = att.value("worker", "");
    std::string rel = att.value("path", "");
    if (rel.rfind("/workspace/", 0) == 0) rel.erase(0, 11);
    if (rel.empty())
        rel = "attachments/" + current_thread_ + "/" + name;

    const fs::path cache =
        fs::path(Glib::get_user_cache_dir()) / "hivemind-client" /
        "attachments" / current_thread_ / name;

    std::error_code ec;
    if (fs::is_regular_file(cache, ec) && fs::file_size(cache, ec) > 0) {
        show_video_widget(holder, cache.string(), name);
        return;
    }

    auto* ph = Gtk::make_managed<Gtk::Label>("loading video: " + name);
    ph->add_css_class("hv-time");
    ph->set_halign(Gtk::Align::START);
    holder->append(*ph);

    const std::string key = cache.string();
    auto weak = std::make_shared<Gtk::Box*>(holder);
    holder->signal_destroy().connect([weak] { *weak = nullptr; });
    const std::string tid = current_thread_;
    if (!image_downloads_.insert(key).second) {
        // A re-render during a download creates a NEW holder. The original
        // completion belongs to the old (now destroyed) holder, so merely
        // returning here stranded this one on "loading video" forever.
        // Wait for the shared download, then render into THIS holder. If
        // it failed, make one fresh attempt rather than keeping a dead card.
        auto retried = std::make_shared<bool>(false);
        Glib::signal_timeout().connect(
            [this, weak, key, tid, name, att, retried]() -> bool {
                if (!alive_ || !*weak || tid != current_thread_) return false;
                std::error_code wait_ec;
                if (fs::is_regular_file(key, wait_ec) &&
                    fs::file_size(key, wait_ec) > 0) {
                    while (auto* child = (*weak)->get_first_child())
                        (*weak)->remove(*child);
                    show_video_widget(*weak, key, name);
                    return false;
                }
                if (image_downloads_.count(key) != 0) return true;
                while (auto* child = (*weak)->get_first_child())
                    (*weak)->remove(*child);
                if (!*retried) {
                    *retried = true;
                    load_video_attachment(*weak, att);
                } else {
                    auto* el = Gtk::make_managed<Gtk::Label>(
                        "video unavailable; use External player to retry");
                    el->add_css_class("hv-time");
                    el->set_halign(Gtk::Align::START);
                    (*weak)->append(*el);
                }
                return false;
            }, 500);
        return;
    }

    run_async([this, async = async_, rel, worker, key, tid, name, weak] {
        std::string err;
        try {
            std::string bytes =
                async->api.download("/api/files/download?path=" +
                              ApiClient::url_encode(rel) +
                              (worker.empty() ? "" :
                               "&worker=" + ApiClient::url_encode(worker)));
            std::error_code ecw;
            fs::create_directories(fs::path(key).parent_path(), ecw);
            // .part + rename: never leave a truncated file at the final
            // cache path (see download_to_cache).
            const std::string part = key + ".part";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                out.write(bytes.data(), (std::streamsize)bytes.size());
                out.close();
                if (!out || bytes.empty()) err = "write failed";
            }
            if (err.empty()) {
                fs::rename(part, key, ecw);
                if (ecw) { fs::remove(part, ecw); err = "cache rename failed"; }
            } else {
                std::error_code ecrm;
                fs::remove(part, ecrm);
            }
        } catch (const std::exception& e) {
            err = e.what();
        }
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, key, tid, name, weak, err] {
            image_downloads_.erase(key);
            if (!alive_ || !*weak || tid != current_thread_) return;
            while (auto* child = (*weak)->get_first_child())
                (*weak)->remove(*child);
            if (err.empty()) {
                show_video_widget(*weak, key, name);
            } else {
                auto* el = Gtk::make_managed<Gtk::Label>(
                    "video unavailable: " + err);
                el->add_css_class("hv-time");
                el->set_halign(Gtk::Align::START);
                (*weak)->append(*el);
            }
        });
        async->dispatcher.emit();
    });
}

// ── Audio attachment cards ─────────────────────────────────────────────────
// Same download/cache pattern as video (Phase E), via the shared
// resolve_attachment/download_to_cache helpers. The card mirrors the
// Android audio card: a big round play/pause button plus filename and
// size. Playback opens the desktop's assigned media player; no separate
// in-process audio pipeline is created.

void HiveWindow::show_audio_widget(Gtk::Box* holder, const std::string& file,
                                   const std::string& name) {
    namespace fs = std::filesystem;
    // 2026-10-23: the card has no player of its own anymore — \u25b6
    // opens the desktop's assigned app (mpv etc.) in a detached child.
    // No gstreamer in-process (decodebin3 g_error-aborts are uncatchable),
    // no gst-play window, no pid bookkeeping.

    auto* card = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
    card->add_css_class("hv-audio-card");
    card->set_halign(Gtk::Align::START);

    auto* play = Gtk::make_managed<Gtk::Button>("\u25b6");
    play->add_css_class("hv-audio-play");
    play->set_tooltip_text("Play " + name);
    set_accessible_button_label(*play, "Play " + name + " in default media player");
    card->append(*play);

    auto* text = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    text->set_valign(Gtk::Align::CENTER);
    auto* title = Gtk::make_managed<Gtk::Label>(name);
    title->set_halign(Gtk::Align::START);
    title->set_ellipsize(Pango::EllipsizeMode::MIDDLE);
    title->set_max_width_chars(44);
    text->append(*title);
    std::error_code ec;
    const auto bytes = fs::file_size(file, ec);
    if (!ec && bytes > 0) {
        char buf[32];
        if (bytes >= 1 << 20)
            std::snprintf(buf, sizeof buf, "%.1f MB", bytes / 1048576.0);
        else
            std::snprintf(buf, sizeof buf, "%.0f KB", bytes / 1024.0);
        auto* size = Gtk::make_managed<Gtk::Label>(buf);
        size->add_css_class("hv-time");
        size->set_halign(Gtk::Align::START);
        text->append(*size);
    }
    card->append(*text);
    holder->append(*card);

    // 2026-10-23: the \u25b6 button opens the file in the desktop's
    // assigned app via the default-uri launcher (xdg-open equivalent) —
    // the homemade gst-play player and its pid/chip bookkeeping are
    // gone (lee: "un-make it; don't reinvent the wheel").
    play->signal_clicked().connect([file] {
        Gio::AppInfo::launch_default_for_uri("file://" + file);
    });
}

void HiveWindow::load_audio_attachment(Gtk::Box* holder,
                                       const nlohmann::json& att) {
    namespace fs = std::filesystem;
    const std::string name = att.value("name", "audio");
    std::string rel, worker;
    fs::path cache;
    resolve_attachment(att, current_thread_, rel, worker, cache);

    std::error_code ec;
    if (fs::is_regular_file(cache, ec) && fs::file_size(cache, ec) > 0) {
        show_audio_widget(holder, cache.string(), name);
        return;
    }

    auto* ph = Gtk::make_managed<Gtk::Label>("loading audio: " + name);
    ph->add_css_class("hv-time");
    ph->set_halign(Gtk::Align::START);
    holder->append(*ph);

    const std::string key = cache.string();
    if (!image_downloads_.insert(key).second)
        return;   // already downloading (re-render)

    auto weak = std::make_shared<Gtk::Box*>(holder);
    holder->signal_destroy().connect([weak] { *weak = nullptr; });

    const std::string tid = current_thread_;
    run_async([this, async = async_, rel, worker, cache, key, tid, name, weak] {
        const std::string err = download_to_cache(api_, rel, worker, cache);
        std::lock_guard<std::mutex> lk(async->queue_m);
        async->done_queue.push_back([this, async, key, tid, name, weak, err] {
            image_downloads_.erase(key);
            if (!alive_ || !*weak || tid != current_thread_) return;
            while (auto* child = (*weak)->get_first_child())
                (*weak)->remove(*child);
            if (err.empty()) {
                show_audio_widget(*weak, key, name);
            } else {
                auto* el = Gtk::make_managed<Gtk::Label>(
                    "audio unavailable: " + err);
                el->add_css_class("hv-time");
                el->set_halign(Gtk::Align::START);
                (*weak)->append(*el);
            }
        });
        async->dispatcher.emit();
    });
}

// ── callbacks ───────────────────────────────────────────────────────────────

void HiveWindow::set_composer_enabled(bool enabled) {
    const bool opening = !opening_dm_agent_.empty();
    const bool sending = sending_threads_.contains(current_thread_);
    entry_.set_sensitive(enabled && !opening && !sending);
    steer_btn_.set_sensitive(enabled && !opening && !sending && !upload_in_flight_ &&
                             !steer_tasks_.empty() && pending_attachments_.empty());
    send_btn_.set_sensitive(enabled && !opening && !sending &&
                            !upload_in_flight_);
    attach_btn_.set_sensitive(enabled && !opening && !sending &&
                              !upload_in_flight_);
}

void HiveWindow::save_composer_draft() {
    if (current_thread_.empty()) return;
    composer_text_by_thread_[current_thread_] = entry_.get_text().raw();
    composer_attachments_by_thread_[current_thread_] = pending_attachments_;
}

void HiveWindow::activate_conversation(const std::string& id,
                                       const std::string& dm_agent) {
    if (id.empty())
        throw std::invalid_argument("refusing to open an empty conversation id");

    save_composer_draft();
    ++dm_request_;  // invalidate any slower agent-DM response
    opening_dm_agent_.clear();
    steer_tasks_.clear();
    steer_target_.set_visible(false);
    current_thread_ = id;
    current_dm_agent_ = dm_agent;
    update_usage_bar();

    last_message_id_.clear();
    rendered_msg_ids_.clear();
    chat_stick_bottom_ = true;
    while (auto* c = messages_box_.get_first_child())
        messages_box_.remove(*c);
    live_row_ = nullptr;
    live_label_ = nullptr;
    live_agent_key_.clear();
    load_earlier_btn_ = nullptr;
    has_more_history_ = false;
    oldest_message_id_.clear();
    loading_earlier_ = false;
    rendered_.clear();

    const auto text = composer_text_by_thread_.find(id);
    entry_.set_text(text == composer_text_by_thread_.end() ? "" : text->second);
    const auto atts = composer_attachments_by_thread_.find(id);
    pending_attachments_ = atts == composer_attachments_by_thread_.end()
        ? json::array() : atts->second;
    update_attach_row();

    entry_.set_placeholder_text("Message the team…  (Enter to send)");
    set_composer_enabled(true);
    update_thread_title();
    select_thread_row(id);
    for (const auto& t : threads_)
        if (t.value("id", "") == id)
            last_seen_activity_[id] = t.value("last_activity", "");
    maybe_post_user_read(id);
    poll_chat();
}

void HiveWindow::select_thread_row(const std::string& id) {
    if (id.empty()) return;
    for (auto* child = threads_list_.get_first_child(); child;
         child = child->get_next_sibling()) {
        auto* row = dynamic_cast<Gtk::ListBoxRow*>(child);
        if (!row) continue;
        auto* rid = static_cast<std::string*>(row->get_data("thread_id"));
        if (rid && *rid == id) {
            threads_list_.select_row(*row);
            return;
        }
    }
}

void HiveWindow::activate_agent_row(Gtk::ListBoxRow* row) {
    if (agent_menu_open_) return;
    if (!row) return;
    auto* id = static_cast<std::string*>(row->get_data("agent_id"));
    if (!id) return;
    const std::string aid = *id;
    auto agent = std::find_if(agents_.begin(), agents_.end(),
        [&aid](const json& a) { return a.value("id", "") == aid; });
    if (agent == agents_.end()) return;

    // Re-selecting the successfully opened agent only re-enters voice. If a
    // previous open failed, current_dm_agent_ was not changed and this click
    // performs a real retry instead of returning early.
    if (aid == current_dm_agent_ && !current_thread_.empty() &&
        opening_dm_agent_.empty()) {
        maybe_show_voice(*agent);
        return;
    }

    const auto request = ++dm_request_;
    const auto voice_intent = ++voice_request_;
    opening_dm_agent_ = aid;
    set_composer_enabled(false);
    set_status("Opening " + agent->value("name", aid) + "…");

    run_async([this, async = async_, aid, agent = *agent, request, voice_intent] {
        json thread;
        std::string error;
        try {
            thread = async->api.create_thread("", {aid}, /*reuse_dm=*/true);
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = "unknown conversation-open failure";
        }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back(
                [this, async, aid, agent, request, voice_intent,
                 thread = std::move(thread), error = std::move(error)] {
                    if (!alive_ || request != dm_request_ ||
                        opening_dm_agent_ != aid)
                        return;
                    if (!error.empty()) {
                        opening_dm_agent_.clear();
                        set_composer_enabled(!current_thread_.empty());
                        set_status("Could not open " +
                                   agent.value("name", aid) + ": " + error);
                        return;
                    }
                    activate_conversation(thread.at("id").get<std::string>(), aid);
                    set_composer_enabled(true);
                    set_status("Connected");
                    refresh_threads();
                    if (voice_intent == voice_request_) maybe_show_voice(agent);
                });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::maybe_show_voice(const nlohmann::json& agent) {
    if (agent_menu_open_) return;
    const std::string agent_id = agent.value("id", "");
    if (agent_id.empty()) return;
    const auto request = ++voice_request_;
    const auto chimpflow_url = voice_prefs_.chimpflowUrl();
    const auto key = voice_prefs_.chimpflowKey();
    run_async([this, async = async_, agent, agent_id, request, chimpflow_url, key] {
        // A healthy gateway without its locally configured key cannot drive
        // either STT or TTS. In that case preserve the ordinary agent-click
        // behavior rather than opening a voice page that cannot work.
        hv::ChimpFlowClient chimpflow{chimpflow_url, key};
        const bool available = !key.empty() && chimpflow.healthy();
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, agent, agent_id, request, available] {
                if (!alive_ || agent_menu_open_ || request != voice_request_) return;
                voice_available_ = available;
                // The user may have opened another thread while localhost
                // health was being checked. Never switch back unexpectedly.
                if (available && current_dm_agent_ == agent_id)
                    show_voice(agent);
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::show_voice(const nlohmann::json& agent) {
    stop_agent_message_speech();
    if (voice_) show_sidebar();

    // Hive Client owns hub credentials. Reuse voice-only preferences such
    // as per-agent speaker assignments, but never fork connection settings.
    voice_prefs_.setBase(server_url_);
    voice_prefs_.setApiKey(api_.api_key());

    hv::AgentInfo info = voice_agent_info(agent);

    voice_builder_ = Gtk::Builder::create_from_resource(
        "/org/hivemind/voice/ui/voice.ui");
    voice_ = Gtk::Builder::get_widget_derived<hv::VoiceView>(
        voice_builder_, "voiceRoot", voice_prefs_, std::move(info));
    voice_->signal_back().connect([this] { show_sidebar(); });
    voice_->updateAgents(voice_agent_infos(agents_));
    left_stack_.add(*voice_, "voice");
    left_stack_.set_visible_child("voice");

    // System-wide push-to-talk, scoped strictly to this embedded voice page.
    // Back/thread changes/window close destroy the portal session. The weak
    // UI token and view identity also reject an Activated already queued
    // before teardown; it must never retarget a later agent's voice page.
    auto* const shortcut_view = voice_;
    voice_shortcut_activations_ = 0;
    voice_shortcuts_ = std::make_unique<hv::GlobalShortcuts>(
        [this, shortcut_view, weak_ui = std::weak_ptr<int>(ui_lifetime_token_)] {
            if (weak_ui.expired()) return;
            if (!alive_ || voice_ != shortcut_view || !shortcut_view) return;
            ++voice_shortcut_activations_;
            shortcut_view->toggleTalk();
        });
    voice_shortcuts_->bind("LOGO+ALT+BackSpace");
}

void HiveWindow::show_sidebar() {
    ++voice_request_;
    voice_shortcuts_.reset();  // closes the portal session before voice dies
    left_stack_.set_visible_child("sidebar");
    if (!voice_) return;
    left_stack_.remove(*voice_);
    voice_ = nullptr;
    voice_builder_.reset();
    // Leave the same DM open on the right, but allow its agent row to be
    // clicked again to re-enter voice without selecting another agent first.
    roster_list_.unselect_all();
}

void HiveWindow::on_thread_selected() {
    auto* row = threads_list_.get_selected_row();
    if (!row) return;
    auto* id = static_cast<std::string*>(row->get_data("thread_id"));
    if (!id || (*id == current_thread_ && opening_dm_agent_.empty())) return;
    show_sidebar();
    activate_conversation(*id);
    // Clear unread dots immediately; signature-gated refreshes may not rebuild.
    rebuild_thread_list();
}

bool HiveWindow::on_send(bool steer) {
    if (current_thread_.empty()) {
        set_status("Select an agent or thread first — message not sent.");
        return false;
    }
    if (!opening_dm_agent_.empty()) {
        set_status("Wait for the conversation to finish opening.");
        return false;
    }
    const std::string tid = current_thread_;
    if (sending_threads_.contains(tid)) {
        set_status("The previous message is still sending.");
        return false;
    }
    if (upload_in_flight_) {
        set_status("Wait for the attachment upload to finish.");
        return false;
    }

    const std::string text = entry_.get_text().raw();
    const json atts = pending_attachments_;
    if (text.empty() && atts.empty()) return false;
    const auto target = steer_target_.get_selected();
    if (steer && (target >= steer_tasks_.size() || !atts.empty())) return false;
    const std::string steer_task = steer ? steer_tasks_[target] : "";

    // Keep the draft visible and intact until the hub accepts it. Selection
    // changes save/restore per-thread copies; completion only clears `tid`.
    save_composer_draft();
    sending_threads_.insert(tid);
    set_composer_enabled(true);
    set_status(steer ? "Steering…" : "Sending…");

    run_async([this, async = async_, tid, text, atts, steer_task] {
        std::string error;
        try {
            async->api.post_message(tid, text, atts, steer_task);
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = "unknown message-send failure";
        }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, tid, error, steer_task] {
                if (!alive_) return;
                sending_threads_.erase(tid);
                if (error.empty()) {
                    composer_text_by_thread_.erase(tid);
                    composer_attachments_by_thread_.erase(tid);
                    if (current_thread_ == tid) {
                        entry_.set_text("");
                        pending_attachments_ = json::array();
                        update_attach_row();
                        set_status(steer_task.empty() ? "Message sent." : "Guidance accepted.");
                        poll_chat();
                    }
                    refresh_threads();
                } else {
                    // entry_ and this thread's saved attachments still hold
                    // the complete draft, even if the user changed threads.
                    if (current_thread_ == tid)
                        set_status("Message not sent; draft preserved: " + error);
                    if (error.find("401") != std::string::npos ||
                        error.find("bearer") != std::string::npos ||
                        error.find("api key") != std::string::npos)
                        maybe_show_connect_dialog();
                }
                set_composer_enabled(!current_thread_.empty());
            });
        }
        async->dispatcher.emit();
    });
    return true;
}

void HiveWindow::update_attach_row() {
    const auto n = pending_attachments_.size();
    if (n == 0 && !upload_in_flight_) {
        attach_spinner_.stop();
        attach_spinner_.set_visible(false);
        attach_row_.set_visible(false);
        return;
    }
    std::string s;
    if (upload_in_flight_) {
        s = std::string(upload_preparing_ ? "Preparing " : "Uploading ") +
        upload_name_ + "…";
        if (n > 0)
        s += "  ·  " + std::to_string(n) + " attached";
        attach_spinner_.start();
    } else {
        attach_spinner_.stop();
        s = "📎 " + pending_attachments_[0].value("name", "file");
        if (n > 1) s += "  (+" + std::to_string(n - 1) + " more)";
    }
    attach_spinner_.set_visible(upload_in_flight_);
    attach_clear_btn_.set_visible(n > 0);
    attach_label_.set_label(s);
    attach_row_.set_visible(true);
}

void HiveWindow::on_attach() {
    if (current_thread_.empty()) {
        // 2026-09-17: this used to return silently — the click looked dead.
        set_status("Select an agent or thread first — nothing to attach to.");
        return;
    }
    auto dialog = Gtk::FileDialog::create();   // refcounted — kept by capture
    dialog->set_title("Attach a file");
    dialog->open(*this, [this, dialog](Glib::RefPtr<Gio::AsyncResult>& result) {
        Glib::RefPtr<Gio::File> file;
        try { file = dialog->open_finish(result); }
        catch (const Glib::Error& e) {
            // Cancel/dismiss is normal; anything else deserves feedback
            // (the old catch(...) swallowed real portal errors silently).
            if (e.domain() != GTK_DIALOG_ERROR)
                set_status(std::string{"File dialog error: "} + e.what());
            return;
        }
        catch (...) { return; }
        if (!file) return;
        const std::string path = file->get_path();
        if (path.empty()) return;
        attach_picked_file(path);
    });
}

void HiveWindow::attach_picked_file(const std::string& path) {
    const std::string tid = current_thread_;
    if (path.empty() || tid.empty()) return;
    if (upload_in_flight_) {
        set_status("Wait for the current attachment upload to finish.");
        return;
    }
    if (sending_threads_.contains(tid)) {
        set_status("Wait for the current message to finish sending.");
        return;
    }
    save_composer_draft();
    namespace fs = std::filesystem;
    const std::string name = fs::path(path).filename().string();
    upload_in_flight_ = true;
    upload_preparing_ = true;
    upload_name_ = name;
    attach_btn_.set_sensitive(false);
    update_attach_row();
    set_status("Preparing " + name + "…");
    run_async([this, async = async_, tid, path, name] {
        json meta;
        std::string err;
        try {
            auto prepared = attachment_upload::prepare(path);
            {
                std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back([this, async, name, resized = prepared.resized] {
                    if (!alive_ || !upload_in_flight_) return;
                    upload_preparing_ = false;
                    update_attach_row();
                    set_status(std::string(resized
                        ? "Image resized to 1024 px — uploading "
                        : "Uploading ") + name + "…");
                });
            }
            async->dispatcher.emit();
            meta = async->api.upload_attachment(tid, prepared.filename,
                                          prepared.bytes);
        } catch (const std::exception& e) {
            err = e.what();
        } catch (...) {
            err = "unexpected upload failure: " + path;
        }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, tid, meta, err] {
                if (!alive_) return;
                upload_in_flight_ = false;
                upload_preparing_ = false;
                upload_name_.clear();
                set_composer_enabled(!current_thread_.empty());
                if (err.empty()) {
                    auto& draft = composer_attachments_by_thread_[tid];
                    if (!draft.is_array()) draft = json::array();
                    draft.push_back(meta);
                    if (current_thread_ == tid) {
                        pending_attachments_ = draft;
                        set_status("Attached " + meta.value("name", "file") +
                                   " — send a message to deliver it");
                    }
                } else if (current_thread_ == tid) {
                    set_status("Upload failed: " + err);
                }
                update_attach_row();
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::show_agent_menu(Gtk::Widget& anchor, const nlohmann::json& agent,
                                 double x, double y) {
    // Keep menu buttons outside the row's input hierarchy. Their primary
    // clicks must never bubble through the list as row activations.
    const graphene_point_t from{static_cast<float>(x), static_cast<float>(y)};
    graphene_point_t location;
    if (!gtk_widget_compute_point(anchor.gobj(), GTK_WIDGET(roster_scroll_.gobj()),
                                  &from, &location)) return;
    agent_menu_open_ = true;
    ++voice_request_;
    auto* pop = Gtk::make_managed<Gtk::Popover>();
    pop->set_has_arrow(false);
    pop->set_autohide(true);
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    box->set_margin(4);
    auto mk = [&](const char* label, const char* css,
                  std::function<void()> fn) {
        auto* b = Gtk::make_managed<Gtk::Button>(label);
        b->set_has_frame(false);
        b->add_css_class("hv-menu-item");
        if (css) b->add_css_class(css);
        b->signal_clicked().connect([pop, fn = std::move(fn)] {
            pop->popdown();
            fn();
        });
        box->append(*b);
    };
    mk("\u23F9 Stop", "destructive-action",
       [this, agent] { on_stop_agent(agent); });
    mk("\U0001F5A5 Computer", nullptr, [this, agent] { show_agent_screen(agent); });
    mk("\U0001F441 Computer (view-only)", nullptr,
       [this, agent] { show_agent_screen(agent, true); });
    mk("\U0001F4CB Exec log", nullptr, [this, agent] { show_exec_log(agent); });
    // Agent menu = agent-scoped action: Add a task FOR THIS agent
    // (preselected). The full manager lives on the title bar.
    mk("\u23F0 Schedule Task\u2026", nullptr,
       [this, agent] { show_task_dialog(agent.value("id", "")); });
    mk("Skills\u2026", nullptr, [this, agent] { show_skills_dialog(agent); });
    mk("Inspector\u2026", nullptr, [this, agent] { show_inspector(agent); });
    mk("Edit Agent", nullptr, [this, agent] { on_edit_agent(agent); });
    mk("Delete Agent", "destructive-action", [this, agent] { on_delete_agent(agent); });
    pop->set_child(*box);
    pop->set_parent(roster_scroll_);
    Gdk::Rectangle rect(int(location.x), int(location.y), 1, 1);
    pop->set_pointing_to(rect);
    pop->signal_closed().connect([this, pop] {
        agent_menu_open_ = false;
        pop->unparent();
    });
    pop->popup();
}

// ── Agent Computer screen (embedded noVNC via WebKitGTK) ───────────────────
// Right-click an agent → Computer. Loads the server's screen URL, which
// redirects to noVNC with autoconnect + the per-agent VNC password filled.
// The ?key= sets the HttpOnly screen cookie on first load, so the WS
// handshake inside WebKit authenticates too. Without WebKitGTK the menu
// item falls back to the system browser.
void HiveWindow::show_agent_screen(const nlohmann::json& agent, bool view_only) {
    const std::string id = agent.value("id", "");
    if (id.empty()) return;
    const std::string name = agent.value("name", id);
    std::string url = api_.base_url() + "/screen/" + id +
                      "/?key=" + api_.api_key();
    if (view_only) url += "&view_only=1";

#ifdef HIVEMIND_WITH_WEBKIT
    auto* win = Gtk::make_managed<Gtk::Window>();
    win->set_title("Computer — " + name + " (starting…)");
    win->set_default_size(1320, 860);
    win->set_transient_for(*this);

    // WebKitWebView is plain GTK4 C API — embeds fine in a gtkmm window.
    auto* wv = webkit_web_view_new();
    gtk_widget_set_vexpand(wv, TRUE);
    gtk_widget_set_hexpand(wv, TRUE);
    win->set_child(*Glib::wrap(GTK_WIDGET(wv)));
    win->present();

    // Bring-up can take MINUTES (standard agents are recreated from the
    // browser image; x11vnc/websockify then start inside). The old fixed
    // 3s delay virtually guaranteed the 503 "screen not running" page.
    // Start, poll status until the worker reports the stack up, THEN
    // load noVNC. alive guards against the user closing the window
    // mid-poll (detached thread outliving the widgets).
    auto alive = std::make_shared<bool>(true);
    win->signal_destroy().connect([alive] { *alive = false; });
    run_async([this, async = async_, id, url, wv, win, name, alive] {
        try { async->api.screen_start(id); } catch (...) {}
        bool up = false;
        for (int i = 0; i < 48 && !up; ++i) {   // ~4 min cap, 5s ticks
            try {
                up = async->api.screen_status(id).value("running", false);
            } catch (...) {}
            if (!up) std::this_thread::sleep_for(std::chrono::seconds(5));
        }
        Glib::signal_idle().connect_once([wv, win, url, name, up, alive] {
            if (!*alive) return;
            if (up) {
                win->set_title("Computer — " + name);
                webkit_web_view_load_uri(WEBKIT_WEB_VIEW(wv), url.c_str());
            } else {
                win->set_title("Computer — " + name +
                               " (screen failed to start — close and retry)");
            }
        });
    });
#else
    // System-browser fallback: same poll, then open.
    run_async([this, async = async_, id, url] {
        try { async->api.screen_start(id); } catch (...) {}
        bool up = false;
        for (int i = 0; i < 48 && !up; ++i) {
            try {
                up = async->api.screen_status(id).value("running", false);
            } catch (...) {}
            if (!up) std::this_thread::sleep_for(std::chrono::seconds(5));
        }
        if (up)
            Glib::signal_idle().connect_once(
                [url] { Gio::AppInfo::launch_default_for_uri(url); });
    });
#endif
}

// ── Exec log viewer (Phase 29) ──────────────────────────────────────────
// Right-click an agent → Exec log. Every command the agent ran in its
// container, newest first — "what did it do" without leaving the app.
void HiveWindow::show_exec_log(const nlohmann::json& agent) {
    const std::string id = agent.value("id", "");
    const std::string name = agent.value("name", "?");
    if (id.empty()) return;

    auto* win = Gtk::make_managed<Gtk::Window>();
    win->set_title("Exec log — " + name);
    win->set_transient_for(*this);
    win->set_default_size(760, 480);

    auto* vbox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    vbox->set_margin(10);
    auto* scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_vexpand(true);
    auto* view = Gtk::make_managed<Gtk::TextView>();
    view->set_editable(false);
    view->set_monospace(true);
    view->set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    scroll->set_child(*view);
    vbox->append(*scroll);
    auto* status = Gtk::make_managed<Gtk::Label>("Loading…");
    status->set_halign(Gtk::Align::START);
    vbox->append(*status);
    win->set_child(*vbox);
    win->present();

    auto buf = view->get_buffer();
    // Theme-aware palettes: Catppuccin Macchiato in dark mode, Latte in
    // light — the dark palette's pale yellow/blue are unreadable on white.
    const bool dm = dark_mode_;
    auto tag_ok  = buf->create_tag("ok");
    tag_ok->property_foreground()  = dm ? "#8aadf4" : "#1e66f5";
    auto tag_bad = buf->create_tag("bad");
    tag_bad->property_foreground() = dm ? "#ed8796" : "#d20f39";
    auto tag_to  = buf->create_tag("to");
    tag_to->property_foreground()  = dm ? "#eed49f" : "#df8e1d";
    auto tag_dim = buf->create_tag("dim");
    tag_dim->property_foreground() = dm ? "#6e738d" : "#6c6f85";

    run_async([this, async = async_, id, name, buf, status, tag_ok, tag_bad, tag_to, tag_dim] {
        std::string err;
        json data;
        try { data = async->api.exec_log(id); }
        catch (const std::exception& e) { err = e.what(); }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, id, name, buf, status, tag_ok, tag_bad,
                                     tag_to, tag_dim, data, err] {
                if (!alive_) return;
                if (!err.empty()) { status->set_text("Error: " + err); return; }
                auto entries = data.value("entries", json::array());
                for (auto& e : entries) {
                    const int code = e.value("exit_code", -1);
                    const bool to = e.value("timed_out", false);
                    auto tag = to ? tag_to : (code == 0 ? tag_ok : tag_bad);
                    std::string head = e.value("ts", "") + "  exit " +
                        std::to_string(code) + (to ? " (timeout)" : "") +
                        "  " + std::to_string(e.value("duration_ms", 0)) + "ms";
                    buf->insert_with_tag(buf->end(), head + "\n", tag_dim);
                    buf->insert_with_tag(buf->end(),
                        "  $ " + e.value("command", "") + "\n", tag);
                }
                status->set_text(std::to_string(entries.size()) +
                                 " entries — newest first");
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::on_edit_agent(const nlohmann::json& agent) {
    show_agent_dialog(&agent);   // dialog reads fields during construction only
}

// ── Phase 14.2: per-agent skills dialog ─────────────────────────────────────
// Two sections: the SHARED global library (toggle per skill — creates/removes
// the agent's symlink via POST /api/agents/:id/global-skills) and the agent's
// own learned skills (read-only — those are the agent's to manage).
void HiveWindow::show_skills_dialog(const nlohmann::json& agent) {
    const std::string agent_id = agent.value("id", "");
    const std::string aname = agent.value("name", "?");
    if (agent_id.empty()) return;

    auto* dialog = Gtk::make_managed<Gtk::Window>();
    dialog->set_title("Skills — " + aname);
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->set_default_size(480, 440);

    auto* outer = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
    outer->set_margin(14);
    // Phase 29: create shared-library skills without leaving the client.
    auto* hdr = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    auto* spacer = Gtk::make_managed<Gtk::Label>("");
    spacer->set_hexpand(true);
    auto* newbtn = Gtk::make_managed<Gtk::Button>("+ New skill");
    newbtn->add_css_class("suggested-action");
    hdr->append(*spacer);
    hdr->append(*newbtn);
    outer->append(*hdr);
    auto* loading = Gtk::make_managed<Gtk::Label>("Loading…");
    loading->add_css_class("dim-label");
    outer->append(*loading);
    dialog->set_child(*outer);
    newbtn->signal_clicked().connect([this, dialog] {
        show_new_skill_dialog(dialog);
    });
    dialog->present();

    run_async([this, async = async_, dialog, outer, loading, agent_id, aname] {
        json global, enabled, local;
        std::string err;
        try {
            global  = async->api.list_global_skills();
            enabled = async->api.agent_global_skills(agent_id);
            local   = async->api.list_agent_skills(agent_id);
        } catch (const std::exception& e) { err = e.what(); }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, dialog, outer, loading, agent_id, aname,
                                   global, enabled, local, err] {
                if (!alive_) return;
                outer->remove(*loading);
                if (!err.empty()) {
                    auto* l = Gtk::make_managed<Gtk::Label>("Failed to load skills: " + err);
                    l->add_css_class("error");
                    outer->append(*l);
                    return;
                }
                std::set<std::string> enabled_set;
                for (auto& s : enabled.value("skills", json::array()))
                    enabled_set.insert(s.get<std::string>());

                auto* scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
                scroll->set_vexpand(true);
                auto* list = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
                scroll->set_child(*list);

                auto* gh = Gtk::make_managed<Gtk::Label>("Shared library");
                gh->set_halign(Gtk::Align::START);
                gh->add_css_class("heading");
                list->append(*gh);

                auto skills = global.value("skills", json::array());
                if (skills.empty()) {
                    auto* l = Gtk::make_managed<Gtk::Label>(
                        "The global library is empty — add skills on the web Skills page.");
                    l->set_halign(Gtk::Align::START);
                    l->set_wrap(true);
                    l->set_max_width_chars(52);
                    l->add_css_class("dim-label");
                    list->append(*l);
                }
                for (auto& s : skills) {
                    const std::string sname = s.value("name", "");
                    auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
                    auto* text = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
                    text->set_hexpand(true);
                    std::string title = sname;
                    std::string ver = s.value("version", "");
                    if (!ver.empty()) title += "  v" + ver;
                    auto* nl = Gtk::make_managed<Gtk::Label>(title);
                    nl->set_halign(Gtk::Align::START);
                    nl->add_css_class("heading");
                    text->append(*nl);
                    std::string desc = s.value("description", "");
                    if (!desc.empty()) {
                        auto* dl = Gtk::make_managed<Gtk::Label>(desc);
                        dl->set_halign(Gtk::Align::START);
                        dl->set_wrap(true);
                        dl->set_max_width_chars(52);
                        dl->set_xalign(0);
                        dl->add_css_class("dim-label");
                        text->append(*dl);
                    }
                    row->append(*text);
                    // Phase 29: delete from the shared library (all agents).
                    auto* del = Gtk::make_managed<Gtk::Button>("\u2715");
                    del->add_css_class("destructive-action");
                    del->set_valign(Gtk::Align::CENTER);
                    del->set_tooltip_text("Delete from shared library");
                    del->signal_clicked().connect([this, async, dialog, sname] {
                        run_async([this, async, dialog, sname] {
                            try { async->api.delete_skill(sname); }
                            catch (...) {}
                            std::lock_guard<std::mutex> lk(async->queue_m);
                            async->done_queue.push_back([this, async, dialog] {
                                if (alive_ && dialog->get_root()) dialog->destroy();
                            });
                            async->dispatcher.emit();
                        });
                    });
                    row->append(*del);
                    auto* sw = Gtk::make_managed<Gtk::Switch>();
                    sw->set_valign(Gtk::Align::CENTER);
                    sw->set_active(enabled_set.count(sname) > 0);
                    // Optimistic toggle: apply visually, POST async, revert on
                    // failure (guard suppresses the recursive signal_changed).
                    auto guard = std::make_shared<bool>(false);
                    sw->property_active().signal_changed().connect(
                        [this, async, sw, agent_id, sname, guard] {
                            if (*guard) return;
                            const bool on = sw->get_active();
                            sw->set_sensitive(false);
                            run_async([this, async, sw, agent_id, sname, on, guard] {
                                std::string err;
                                try { async->api.set_global_skill(agent_id, sname, on); }
                                catch (const std::exception& e) { err = e.what(); }
                                {
                                    std::lock_guard<std::mutex> lk(async->queue_m);
                                    async->done_queue.push_back([this, async, sw, on, guard, err] {
                                        if (!alive_) return;
                                        sw->set_sensitive(true);
                                        if (!err.empty()) {
                                            *guard = true;
                                            sw->set_active(!on);
                                            *guard = false;
                                            set_status("Skill toggle failed: " + err);
                                        }
                                    });
                                }
                                async->dispatcher.emit();
                            });
                        });
                    row->append(*sw);
                    list->append(*row);
                }

                auto locals = local.value("skills", json::array());
                if (!locals.empty()) {
                    auto* lh = Gtk::make_managed<Gtk::Label>("Learned by " + aname);
                    lh->set_halign(Gtk::Align::START);
                    lh->add_css_class("heading");
                    lh->set_margin_top(10);
                    list->append(*lh);
                    for (auto& s : locals) {
                        auto* l = Gtk::make_managed<Gtk::Label>(
                            "\u2022  " + s.get<std::string>());
                        l->set_halign(Gtk::Align::START);
                        l->add_css_class("dim-label");
                        list->append(*l);
                    }
                    auto* note = Gtk::make_managed<Gtk::Label>(
                        "Local skills belong to " + aname + " — it manages them itself.");
                    note->set_halign(Gtk::Align::START);
                    note->set_wrap(true);
                    note->set_max_width_chars(52);
                    note->set_xalign(0);
                    note->add_css_class("dim-label");
                    list->append(*note);
                }
                outer->append(*scroll);
            });
        }
        async->dispatcher.emit();
    });
}


// ── New skill dialog (Phase 29) ─────────────────────────────────────────
// Skills dialog → "+ New skill": create a shared-library skill (SKILL.md)
// without leaving the client. POSTs /api/skills; on success the parent
// skills dialog is closed (user reopens to see the new entry — the dialog
// is modal and cheap).
void HiveWindow::show_new_skill_dialog(Gtk::Window* parent) {
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title("New skill");
    install_dialog_titlebar(*dialog, "New skill");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    dialog->add_button("Create", Gtk::ResponseType::OK);
    dialog->set_default_response(Gtk::ResponseType::OK);
    dialog->set_default_size(560, 420);

    auto* grid = Gtk::make_managed<Gtk::Grid>();
    grid->set_margin(12);
    grid->set_row_spacing(8);
    grid->set_column_spacing(8);

    auto* name = Gtk::make_managed<Gtk::Entry>();
    name->set_placeholder_text("kebab-case-name");
    auto* desc = Gtk::make_managed<Gtk::Entry>();
    desc->set_placeholder_text("One-line description (when to use this skill)");
    auto* content = Gtk::make_managed<Gtk::TextView>();
    content->set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    content->set_monospace(true);
    auto* cscroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    cscroll->set_child(*content);
    cscroll->set_vexpand(true);
    cscroll->add_css_class("hv-prompt-frame");
    auto* err = Gtk::make_managed<Gtk::Label>("");
    err->add_css_class("error");
    err->set_halign(Gtk::Align::START);
    err->set_wrap(true);
    err->set_max_width_chars(64);

    auto add_row = [grid](const char* label, Gtk::Widget* w, int row) {
        auto* l = Gtk::make_managed<Gtk::Label>(label);
        l->set_halign(Gtk::Align::END);
        grid->attach(*l, 0, row);
        w->set_hexpand(true);
        grid->attach(*w, 1, row);
    };
    add_row("Name", name, 0);
    add_row("Description", desc, 1);
    add_row("Instructions", cscroll, 2);
    grid->attach(*err, 1, 3);
    dialog->get_content_area()->append(*grid);

    dialog->signal_response().connect(
        [this, dialog, parent, name, desc, content, err](int r) {
            if (r != (int)Gtk::ResponseType::OK) { dialog->destroy(); return; }
            const std::string skill_name = name->get_text();
            const std::string skill_desc = desc->get_text();
            const std::string skill_content = content->get_buffer()->get_text();
            auto weak_dialog = std::make_shared<Gtk::Dialog*>(dialog);
            auto weak_parent = std::make_shared<Gtk::Window*>(parent);
            dialog->signal_destroy().connect([weak_dialog] {
                *weak_dialog = nullptr;
            });
            if (parent) parent->signal_destroy().connect([weak_parent] {
                *weak_parent = nullptr;
            });
            dialog->set_sensitive(false);
            run_async([this, async = async_, dialog, parent, weak_dialog,
                       weak_parent, err, skill_name, skill_desc, skill_content] {
                std::string error;
                try {
                    async->api.create_skill(skill_name, skill_desc, skill_content);
                } catch (const std::exception& e) {
                    error = e.what();
                }
                {
                    std::lock_guard<std::mutex> lk(async->queue_m);
                    async->done_queue.push_back(
                        [this, dialog, parent, weak_dialog, weak_parent,
                         err, error] {
                            if (!alive_ || !*weak_dialog) return;
                            dialog->set_sensitive(true);
                            if (!error.empty()) {
                                err->set_text(error);
                                return;
                            }
                            dialog->destroy();
                            if (*weak_parent && parent->get_root())
                                parent->destroy();
                        });
                }
            });
        });
    dialog->present();
}

// ── Phase 14.4: agent inspector ─────────────────────────────────────────────
// Read-only details (model, workspace, timestamps, on-disk path) + live
// container status with Start/Stop. Config editing stays in Edit Agent.
void HiveWindow::show_inspector(const nlohmann::json& agent) {
    const std::string agent_id = agent.value("id", "");
    if (agent_id.empty()) return;
    auto* dialog = Gtk::make_managed<Gtk::Window>();
    dialog->set_title("Inspector — " + agent.value("name", "?"));
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->set_default_size(520, 380);

    auto* outer = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 12);
    outer->set_margin(16);

    auto kv = [&](const std::string& k, const std::string& v) {
        auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto* kl = Gtk::make_managed<Gtk::Label>(k);
        kl->add_css_class("dim-label");
        kl->set_halign(Gtk::Align::START);
        kl->set_size_request(130, -1);
        auto* vl = Gtk::make_managed<Gtk::Label>(v.empty() ? "—" : v);
        vl->set_halign(Gtk::Align::START);
        vl->set_selectable(true);
        vl->set_wrap(true);
        vl->set_max_width_chars(48);
        vl->set_xalign(0);
        row->append(*kl);
        row->append(*vl);
        outer->append(*row);
    };
    kv("Model", agent.value("cli", nlohmann::json::object()).value("model", ""));
    kv("Workspace mode", agent.value("workspace_mode", ""));
    // Phase 72: host agents run bare-metal with sudo — make it unmissable.
    if (agent.value("host_agent", false)) {
        auto* hl = Gtk::make_managed<Gtk::Label>(
            "⚠ HOST AGENT — bare-metal with sudo, NO sandbox");
        hl->add_css_class("error-label");
        hl->set_halign(Gtk::Align::START);
        outer->append(*hl);
    }
    kv("Created", agent.value("created_at", ""));
    kv("Updated", agent.value("updated_at", ""));
    kv("Data directory", "~/.local/share/hivemind/agents/" + agent_id + "/");

    auto* ch = Gtk::make_managed<Gtk::Label>("Container");
    ch->set_halign(Gtk::Align::START);
    ch->add_css_class("heading");
    outer->append(*ch);
    auto* cbox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    outer->append(*cbox);
    dialog->set_child(*outer);
    dialog->present();
    load_inspector_container(cbox, dialog, agent_id);
}

void HiveWindow::load_inspector_container(Gtk::Box* box, Gtk::Window* dialog,
                                          const std::string& agent_id) {
    auto* loading = Gtk::make_managed<Gtk::Label>("Checking container…");
    loading->add_css_class("dim-label");
    loading->set_halign(Gtk::Align::START);
    box->append(*loading);
    run_async([this, async = async_, box, dialog, loading, agent_id] {
        json st; std::string err;
            // v2: container lifecycle lives on the worker; the roster row
            // carries the live brain state (heartbeat-fed).
            try {
                for (auto& a : async->api.list_agents().value("agents", json::array()))
                    if (a.value("id", "") == agent_id) { st = a; break; }
                if (st.is_null()) err = "agent not found";
            } catch (const std::exception& e) { err = e.what(); }
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, box, dialog, loading, agent_id, st, err] {
                if (!alive_) return;
                box->remove(*loading);
                if (!err.empty()) {
                    auto* l = Gtk::make_managed<Gtk::Label>("Status failed: " + err);
                    l->add_css_class("error");
                    box->append(*l);
                    return;
                }
                const std::string state = st.value("state", "down");
                const bool running = (state != "down" && state != "crashed"
                                      && !state.empty());
                auto* sl = Gtk::make_managed<Gtk::Label>(
                    running ? "\u25CF " + state : "\u25CB " + state);
                sl->set_halign(Gtk::Align::START);
                sl->add_css_class(running ? "hv-unread-dot" : "dim-label");
                box->append(*sl);
                auto ck = [&](const std::string& k, const std::string& v) {
                    if (v.empty()) return;
                    auto* l = Gtk::make_managed<Gtk::Label>(k + ": " + v);
                    l->set_halign(Gtk::Align::START);
                    l->add_css_class("dim-label");
                    l->set_selectable(true);
                    box->append(*l);
                };
                ck("worker", st.value("worker", ""));
                ck("model", st.value("model", ""));
                auto* btns = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
                auto act = [&](const char* label, bool sensitive, bool start) {
                    auto* b = Gtk::make_managed<Gtk::Button>(label);
                    b->set_sensitive(sensitive);
                    b->signal_clicked().connect([this, async, box, dialog, agent_id, start] {
                        while (auto* c = box->get_first_child()) box->remove(*c);
                        run_async([this, async, agent_id, start] {
                            std::string err;
                            try { start ? (void)async->api.agent_start(agent_id)
                                        : (void)async->api.agent_stop(agent_id); }
                            catch (const std::exception& e) { err = e.what(); }
                            {
                                std::lock_guard<std::mutex> lk(async->queue_m);
                                async->done_queue.push_back([this, async, err] {
                                    if (!alive_) return;
                                    if (!err.empty()) set_status("Container: " + err);
                                });
                            }
                            async->dispatcher.emit();
                        });
                        // re-poll status shortly after (start/stop can take a moment)
                        Glib::signal_timeout().connect_once(
                            [this, async, box, dialog, agent_id] {
                                if (alive_) load_inspector_container(box, dialog, agent_id);
                            }, 1500);
                    });
                    btns->append(*b);
                };
                act("Start", !running, true);
                act("Stop", running, false);
                box->append(*btns);
            });
        }
        async->dispatcher.emit();
    });
}

void HiveWindow::on_delete_agent(const nlohmann::json& agent) {
    const std::string id = agent.value("id", "");
    set_status("Checking agent ownership…");
    run_async([this, async = async_, agent] {
        nlohmann::json routines_data = nlohmann::json::object();
        try { routines_data = async->api.list_routines(); } catch (...) {}
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, agent, routines_data] {
                if (!alive_) return;
                set_status("");
                const std::string id = agent.value("id", "");
                const std::string name = agent.value("name", "?");
    // What does this agent own? Threads come from the cached roster state;
    // routines are fetched fresh before this dialog opens.
    int n_threads_solo = 0, n_threads_group = 0;
    for (auto& t : threads_) {
        auto ids = t.value("agent_ids", nlohmann::json::array());
        bool has = false;
        for (auto& a : ids) if (a.get<std::string>() == id) { has = true; break; }
        if (!has) continue;
        if (ids.size() <= 1) ++n_threads_solo; else ++n_threads_group;
    }
    nlohmann::json owned_routines = nlohmann::json::array();
    for (auto& r : routines_data.value("routines", nlohmann::json::array()))
        if (r.value("agent_id", "") == id) owned_routines.push_back(r);
    const int n_routines = (int)owned_routines.size();

    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    const std::string title = "Delete agent";
    dialog->set_title(title);
    install_dialog_titlebar(*dialog, title);
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    dialog->add_button("Delete", Gtk::ResponseType::OK);
    dialog->set_default_response(Gtk::ResponseType::CANCEL);  // safe default

    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
    box->set_margin(16);

    auto* head = Gtk::make_managed<Gtk::Label>("Delete \u201C" + name + "\u201D?");
    head->add_css_class("heading");
    head->set_halign(Gtk::Align::START);
    box->append(*head);

    std::string detail = "The roster entry is removed. Conversation history and the workspace stay on disk.";
    if (n_threads_solo > 0 || n_threads_group > 0) {
        detail += "\n\nThreads: ";
        std::vector<std::string> parts;
        if (n_threads_solo)
            parts.push_back(std::to_string(n_threads_solo) + " private thread(s) will be deleted");
        if (n_threads_group)
            parts.push_back(std::to_string(n_threads_group) + " group thread(s) continue without " + name);
        for (size_t i = 0; i < parts.size(); ++i) { if (i) detail += "; "; detail += parts[i]; }
        detail += ".";
    }
    auto* info = Gtk::make_managed<Gtk::Label>(detail);
    info->set_wrap(true);
    info->set_max_width_chars(52);
    info->set_halign(Gtk::Align::START);
    info->add_css_class("dim-label");
    box->append(*info);

    // Reassignment choice — only when the agent actually owns tasks and
    // there is someone else to take them.
    std::vector<Glib::ustring> choices;
    auto* reassign_ids = new std::vector<std::string>();   // freed on response
    if (n_routines > 0) {
        auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        auto* lbl = Gtk::make_managed<Gtk::Label>(
            std::to_string(n_routines) + " scheduled task(s):");
        lbl->set_halign(Gtk::Align::START);
        choices.push_back("Delete them");
        reassign_ids->push_back("");
        for (auto& a : agents_) {
            if (a.value("id", "") == id) continue;
            choices.push_back("Reassign to " + a.value("name", "?"));
            reassign_ids->push_back(a.value("id", ""));
        }
        auto* dd = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(choices));
        dd->set_selected(0);
        row->append(*lbl);
        row->append(*dd);
        box->append(*row);
        box->set_data("reassign_dd", dd);   // no ownership transfer — dialog-owned
    }

    dialog->get_content_area()->append(*box);
    dialog->signal_response().connect(
        [this, dialog, box, id, reassign_ids](int r) {
            std::string reassign;
            if (r == (int)Gtk::ResponseType::OK) {
                if (auto* dd = static_cast<Gtk::DropDown*>(box->get_data("reassign_dd"))) {
                    const auto sel = dd->get_selected();
                    if (sel > 0 && sel < reassign_ids->size())
                        reassign = (*reassign_ids)[sel];
                }
                run_async([this, async = async_, id, reassign] {
                    async->api.delete_agent(id, reassign);
                    {
                        std::lock_guard<std::mutex> lk(async->queue_m);
                        async->done_queue.push_back([this, async] { if (alive_) refresh_all(); });
                    }
                    async->dispatcher.emit();
                });
            }
            delete reassign_ids;
            dialog->destroy();
        });
    dialog->present();

            });
        }
    });
}

void HiveWindow::on_new_task() {
    // Phase 58 follow-up: the title-bar button opens the Scheduled Tasks
    // MANAGER (same as the agent context menu route) — Add lives inside
    // the manager now. No preselect: the user picks the agent in the
    // Add dialog.
    show_routines_dialog("");
}

// Schedule-a-task dialog (routines). Blocking create call on OK — same
// pattern as the worker list fetch in the agent dialog — so server
// validation errors can be shown in-dialog without closing it.
void HiveWindow::show_task_dialog(const std::string& preselect_agent_id,
                                  const nlohmann::json* existing,
                                  std::function<void()> on_saved) {
    const bool editing = existing != nullptr;
    const json er = editing ? *existing : json::object();
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    const char* title = editing ? "Edit scheduled task" : "Add scheduled task";
    dialog->set_title(title);
    install_dialog_titlebar(*dialog, title);
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    dialog->add_button(editing ? "Save" : "Create", Gtk::ResponseType::OK);
    dialog->set_default_response(Gtk::ResponseType::OK);

    auto* grid = Gtk::make_managed<Gtk::Grid>();
    grid->set_margin(12);
    grid->set_row_spacing(8);
    grid->set_column_spacing(8);

    auto* name = Gtk::make_managed<Gtk::Entry>();
    name->set_placeholder_text("Name (e.g. daily-brief)");

    // Agent dropdown (preselected when opened from an agent's menu)
    std::vector<Glib::ustring> agent_names;
    auto agent_ids = std::make_shared<std::vector<std::string>>();  // freed on response
    guint preselect = 0;
    for (auto& a : agents_) {
        agent_names.push_back(a.value("name", "?"));
        agent_ids->push_back(a.value("id", ""));
        if (a.value("id", "") == preselect_agent_id)
            preselect = agent_ids->size() - 1;
    }
    auto* agent_dd = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(agent_names));
    if (!agent_ids->empty()) agent_dd->set_selected(preselect);

    auto* prompt = Gtk::make_managed<Gtk::TextView>();
    prompt->set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    prompt->set_size_request(-1, 72);
    auto* prompt_scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    prompt_scroll->set_child(*prompt);
    prompt_scroll->add_css_class("hv-prompt-frame");

    // Schedule: type dropdown + a stack of per-type field sets
    auto* type_dd = Gtk::make_managed<Gtk::DropDown>(
        Gtk::StringList::create({"Once (one-shot)", "Interval (every N minutes)",
                                 "Daily", "Weekly"}));
    auto* stack = Gtk::make_managed<Gtk::Stack>();

    // once: date + time entries
    auto* once_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    auto* once_date = Gtk::make_managed<Gtk::Entry>();
    once_date->set_placeholder_text("YYYY-MM-DD");
    once_date->set_max_width_chars(12);
    auto* once_time = Gtk::make_managed<Gtk::Entry>();
    once_time->set_placeholder_text("HH:MM UTC");
    once_time->set_max_width_chars(6);
    once_box->append(*once_date);
    once_box->append(*once_time);
    stack->add(*once_box, "once", "Once");

    // interval: minutes spinner
    auto* every = Gtk::make_managed<Gtk::SpinButton>(
        Gtk::Adjustment::create(60, 1, 10080, 5, 30, 0));
    stack->add(*every, "interval", "Interval");

    // daily: time entry
    auto* daily_time = Gtk::make_managed<Gtk::Entry>();
    daily_time->set_placeholder_text("HH:MM UTC (e.g. 09:00)");
    daily_time->set_max_width_chars(10);
    stack->add(*daily_time, "daily", "Daily");

    // weekly: time entry + weekday checkboxes
    auto* weekly_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    auto* weekly_time = Gtk::make_managed<Gtk::Entry>();
    weekly_time->set_placeholder_text("HH:MM UTC (e.g. 09:00)");
    weekly_time->set_max_width_chars(10);
    weekly_box->append(*weekly_time);
    auto* days_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    const char* day_names[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    Gtk::CheckButton* day_checks[7];
    for (int i = 0; i < 7; ++i) {
        day_checks[i] = Gtk::make_managed<Gtk::CheckButton>(day_names[i]);
        if (i >= 1 && i <= 5) day_checks[i]->set_active(true);  // weekdays default
        days_box->append(*day_checks[i]);
    }
    weekly_box->append(*days_box);
    stack->add(*weekly_box, "weekly", "Weekly");

    stack->set_visible_child("once");
    // Edit mode (Phase 29): prefill from the existing routine.
    if (editing) {
        name->set_text(er.value("name", ""));
        prompt->get_buffer()->set_text(er.value("prompt", ""));
        const std::string raid = er.value("agent_id", "");
        for (size_t i = 0; i < agent_ids->size(); ++i)
            if ((*agent_ids)[i] == raid) { agent_dd->set_selected(i); break; }
        agent_dd->set_sensitive(false);   // routine stays bound to its thread/agent
        json sched = er.value("schedule", json::object());
        const std::string st = sched.value("type", "");
        if (st == "interval") {
            type_dd->set_selected(1); stack->set_visible_child("interval");
            every->set_value(sched.value("every_minutes", 60));
        } else if (st == "daily") {
            type_dd->set_selected(2); stack->set_visible_child("daily");
            daily_time->set_text(sched.value("time", ""));
        } else if (st == "weekly") {
            type_dd->set_selected(3); stack->set_visible_child("weekly");
            weekly_time->set_text(sched.value("time", ""));
            for (int i = 0; i < 7; ++i) day_checks[i]->set_active(false);
            for (auto& d : sched.value("days", json::array())) {
                int di = d.get<int>();
                if (di >= 0 && di < 7) day_checks[di]->set_active(true);
            }
        } else {
            const std::string at = sched.value("at", "");
            const auto tpos = at.find('T');
            if (tpos != std::string::npos) {
                once_date->set_text(at.substr(0, tpos));
                once_time->set_text(at.substr(tpos + 1));
            }
        }
    }
    type_dd->property_selected().signal_changed().connect([type_dd, stack] {
        const char* names[4] = {"once", "interval", "daily", "weekly"};
        const auto sel = type_dd->get_selected();
        if (sel < 4) stack->set_visible_child(names[sel]);
    });

    auto* err = Gtk::make_managed<Gtk::Label>("");
    err->add_css_class("error");
    err->set_halign(Gtk::Align::START);
    err->set_wrap(true);
    err->set_max_width_chars(64);

    auto add_row = [grid](const char* label, Gtk::Widget* w, int row) {
        auto* l = Gtk::make_managed<Gtk::Label>(label);
        l->set_halign(Gtk::Align::END);
        grid->attach(*l, 0, row);
        w->set_hexpand(true);
        grid->attach(*w, 1, row);
    };
    add_row("Name", name, 0);
    add_row("Agent", agent_dd, 1);
    add_row("Prompt", prompt_scroll, 2);
    add_row("Schedule", type_dd, 3);
    grid->attach(*stack, 1, 4);
    // UTC reminder (2026-08-27): schedules fire on the UTC clock, and the
    // user must enter times accordingly — say so right under the fields.
    auto* utc_note = Gtk::make_managed<Gtk::Label>("All times are UTC (server clock)");
    utc_note->add_css_class("dim-label");
    utc_note->add_css_class("caption");
    utc_note->set_halign(Gtk::Align::START);
    grid->attach(*utc_note, 1, 5);
    grid->attach(*err, 1, 6);
    dialog->get_content_area()->append(*grid);

    dialog->signal_response().connect(
        [this, dialog, name, agent_dd, agent_ids, prompt, type_dd,
         once_date, once_time, every, daily_time, weekly_time, day_checks, err,
         editing, er, on_saved](int r) {
            if (r != (int)Gtk::ResponseType::OK) {
                dialog->destroy();
                return;
            }
            const std::string n = name->get_text();
            const auto asel = agent_dd->get_selected();
            const std::string aid = asel < agent_ids->size() ? (*agent_ids)[asel] : "";
            const std::string p = prompt->get_buffer()->get_text();
            // Build the schedule spec from the visible stack page
            nlohmann::json sched;
            const auto tsel = type_dd->get_selected();
            if (tsel == 0) {
                sched = {{"type", "once"},
                         {"at", once_date->get_text().raw() + "T" + once_time->get_text().raw()}};
            } else if (tsel == 1) {
                sched = {{"type", "interval"},
                         {"every_minutes", every->get_value_as_int()}};
            } else if (tsel == 2) {
                sched = {{"type", "daily"}, {"time", daily_time->get_text().raw()}};
            } else {
                nlohmann::json days = nlohmann::json::array();
                for (int i = 0; i < 7; ++i)
                    if (day_checks[i]->get_active()) days.push_back(i);
                sched = {{"type", "weekly"}, {"time", weekly_time->get_text().raw()},
                         {"days", days}};
            }
            if (n.empty() || p.empty() || aid.empty()) {
                err->set_text("name, agent and prompt are required");
                return;
            }
            auto weak_dialog = std::make_shared<Gtk::Dialog*>(dialog);
            dialog->signal_destroy().connect([weak_dialog] {
                *weak_dialog = nullptr;
            });
            dialog->set_sensitive(false);
            run_async([this, async = async_, dialog, weak_dialog, err,
                       editing, er, aid, n, p, sched, on_saved] {
                std::string error;
                try {
                    if (editing)
                        async->api.update_routine(er.value("id", ""), n, p, sched);
                    else
                        async->api.create_routine(aid, n, p, sched);
                } catch (const std::exception& e) {
                    error = e.what();
                }
                {
                    std::lock_guard<std::mutex> lk(async->queue_m);
                    async->done_queue.push_back(
                        [this, dialog, weak_dialog, err, error, on_saved] {
                            if (!alive_ || !*weak_dialog) return;
                            dialog->set_sensitive(true);
                            if (!error.empty()) {
                                err->set_text(error);
                                return;
                            }
                            dialog->destroy();
                            // Phase 58: let the caller refresh (the Scheduled
                            // Tasks list reloads itself after Add/Edit).
                            if (on_saved) on_saved();
                            refresh_all();
                        });
                }
            });
        });
    dialog->present();
}


// ── Routines manager (Phase 29) ─────────────────────────────────────────
// Roster right-click → Routines…: every scheduled task with Edit / Run now /
// enable toggle / Delete. Edit reuses the task dialog in edit mode (PATCH).
void HiveWindow::show_routines_dialog(const std::string& preselect_agent_id) {
    auto* win = Gtk::make_managed<Gtk::Window>();
    win->set_title("Scheduled Tasks");
    win->set_transient_for(*this);
    win->set_default_size(760, 520);

    auto* vbox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    vbox->set_margin(10);
    auto* scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_vexpand(true);
    auto* list = Gtk::make_managed<Gtk::ListBox>();
    list->add_css_class("boxed-list");
    // Expanding an agent must not select/highlight its entire task group.
    list->set_selection_mode(Gtk::SelectionMode::NONE);
    scroll->set_child(*list);
    vbox->append(*scroll);
    auto* status = Gtk::make_managed<Gtk::Label>("Loading…");
    status->set_halign(Gtk::Align::START);
    vbox->append(*status);
    auto* add_btn = Gtk::make_managed<Gtk::Button>("\u2795 Add task\u2026");
    add_btn->set_halign(Gtk::Align::START);
    vbox->append(*add_btn);
    win->set_child(*vbox);

    // Keep the user's expanded/collapsed choices across data reloads.
    auto collapsed = std::make_shared<std::unordered_set<std::string>>();
    auto reload = std::make_shared<std::function<void()>>();
    add_btn->signal_clicked().connect(
        [this, preselect_agent_id, reload] {
            show_task_dialog(preselect_agent_id, nullptr,
                             [reload] { if (*reload) (*reload)(); });
        });
    *reload = [this, list, status, reload, collapsed] {
        run_async([this, async = async_, list, status, reload, collapsed] {
            std::string err; json data;
            try { data = async->api.list_routines(); }
            catch (const std::exception& e) { err = e.what(); }
            {
                std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back(
                    [this, async, list, status, err, data, reload, collapsed] {
                    if (!alive_ || !list->get_root()) return;
                    while (auto* row = list->get_row_at_index(0))
                        list->remove(*row);
                    if (!err.empty()) { status->set_text("Error: " + err); return; }

                    const auto rs = data.value("routines", json::array());
                    struct TaskGroup {
                        std::string name;
                        std::vector<json> tasks;
                    };
                    std::map<std::string, TaskGroup> groups;
                    for (const auto& r : rs) {
                        const std::string aid = r.value("agent_id", "");
                        std::string name = agent_name_of(agents_, aid);
                        if (name == aid) name = "(former agent)";
                        groups[aid].name = name;
                        groups[aid].tasks.push_back(r);
                    }
                    std::vector<std::pair<std::string, TaskGroup>> ordered(
                        groups.begin(), groups.end());
                    std::sort(ordered.begin(), ordered.end(),
                        [](const auto& a, const auto& b) {
                            return a.second.name < b.second.name;
                        });

                    for (const auto& [agent_id, group] : ordered) {
                        auto* expander = Gtk::make_managed<Gtk::Expander>(
                            group.name + "  (" +
                            std::to_string(group.tasks.size()) + ")");
                        expander->set_expanded(
                            collapsed->find(agent_id) == collapsed->end());
                        expander->property_expanded().signal_changed().connect(
                            [collapsed, agent_id, expander] {
                                if (expander->get_expanded())
                                    collapsed->erase(agent_id);
                                else
                                    collapsed->insert(agent_id);
                            });
                        auto* tasks = Gtk::make_managed<Gtk::Box>(
                            Gtk::Orientation::VERTICAL);
                        expander->set_child(*tasks);

                        for (const auto& r : group.tasks) {
                            const std::string rid = r.value("id", "");
                            auto* rowbox = Gtk::make_managed<Gtk::Box>(
                                Gtk::Orientation::HORIZONTAL, 8);
                            rowbox->set_hexpand(true);
                            rowbox->set_margin_start(12);
                            rowbox->set_margin_end(6);
                            rowbox->set_margin_top(6);
                            rowbox->set_margin_bottom(6);

                            auto* text = Gtk::make_managed<Gtk::Box>(
                                Gtk::Orientation::VERTICAL, 2);
                            text->set_hexpand(true);
                            text->set_size_request(0, -1);
                            const std::string task_name = r.value("name", "?");
                            auto* nm = Gtk::make_managed<Gtk::Label>(task_name);
                            nm->set_halign(Gtk::Align::START);
                            nm->add_css_class("heading");
                            nm->set_width_chars(16);
                            nm->set_max_width_chars(48);
                            nm->set_ellipsize(Pango::EllipsizeMode::END);
                            nm->set_tooltip_text(task_name);

                            std::string sum;
                            if (!r.value("schedule_text", "").empty())
                                sum = r.value("schedule_text", "");
                            if (!sum.empty()) sum += "  ·  ";
                            sum += "next: " + r.value("next_fire_at",
                                                     std::string("—"));
                            auto* sub = Gtk::make_managed<Gtk::Label>(sum);
                            sub->set_halign(Gtk::Align::START);
                            sub->add_css_class("dim-label");
                            sub->set_width_chars(16);
                            sub->set_max_width_chars(48);
                            sub->set_ellipsize(Pango::EllipsizeMode::END);
                            sub->set_tooltip_text(sum);
                            text->append(*nm);
                            text->append(*sub);

                            auto* actions = Gtk::make_managed<Gtk::Box>(
                                Gtk::Orientation::HORIZONTAL, 6);
                            actions->set_halign(Gtk::Align::END);
                            actions->set_valign(Gtk::Align::CENTER);
                            actions->set_hexpand(false);
                            auto* sw = Gtk::make_managed<Gtk::Switch>();
                            sw->set_active(r.value("enabled", true));
                            sw->set_valign(Gtk::Align::CENTER);
                            sw->set_tooltip_text(r.value("enabled", true)
                                ? "Enabled — click to pause this task"
                                : "Paused — click to resume this task");
                            sw->property_active().signal_changed().connect(
                                [this, async, rid, sw] {
                                    run_async([this, async, rid, on = sw->get_active()] {
                                        try { async->api.set_routine_enabled(rid, on); }
                                        catch (...) {}
                                    });
                                });
                            auto* run = Gtk::make_managed<Gtk::Button>("\u25B6");
                            run->set_tooltip_text("Run now");
                            run->set_valign(Gtk::Align::CENTER);
                            run->signal_clicked().connect([this, async, rid] {
                                run_async([this, async, rid] {
                                    try { async->api.run_routine(rid); } catch (...) {}
                                });
                            });
                            auto* edit = Gtk::make_managed<Gtk::Button>("Edit");
                            edit->set_valign(Gtk::Align::CENTER);
                            const json rcopy = r;
                            edit->signal_clicked().connect([this, async, rcopy, reload] {
                                show_task_dialog("", &rcopy,
                                    [reload] { if (*reload) (*reload)(); });
                            });
                            auto* del = Gtk::make_managed<Gtk::Button>("\u2715");
                            del->add_css_class("destructive-action");
                            del->set_valign(Gtk::Align::CENTER);
                            del->set_tooltip_text("Delete task");
                            del->signal_clicked().connect(
                                [this, async, rid, task_name, reload] {
                                auto* confirm = Gtk::make_managed<Gtk::Dialog>();
                                confirm->set_title("Delete scheduled task?");
                                confirm->set_transient_for(*this);
                                confirm->set_modal(true);
                                confirm->add_button("Cancel",
                                    Gtk::ResponseType::CANCEL);
                                confirm->add_button("Delete",
                                    Gtk::ResponseType::OK);
                                auto* message = Gtk::make_managed<Gtk::Label>(
                                    "Delete “" + task_name +
                                    "”? This cannot be undone.");
                                message->set_margin(18);
                                message->set_wrap(true);
                                message->set_max_width_chars(48);
                                confirm->get_content_area()->append(*message);
                                confirm->signal_response().connect(
                                    [this, async, confirm, rid, reload](int response) {
                                    if (response == static_cast<int>(
                                            Gtk::ResponseType::OK)) {
                                        run_async([this, async, rid, reload] {
                                            try { async->api.delete_routine(rid); }
                                            catch (...) {}
                                            std::lock_guard<std::mutex> lk(async->queue_m);
                                            async->done_queue.push_back([reload] {
                                                if (*reload) (*reload)();
                                            });
                                            async->dispatcher.emit();
                                        });
                                    }
                                    confirm->destroy();
                                });
                                confirm->present();
                            });
                            actions->append(*sw);
                            actions->append(*run);
                            actions->append(*edit);
                            actions->append(*del);
                            rowbox->append(*text);
                            rowbox->append(*actions);
                            tasks->append(*rowbox);
                        }
                        list->append(*expander);
                    }
                    if (ordered.empty()) {
                        list->append(*Gtk::make_managed<Gtk::Label>(
                            "No scheduled tasks yet."));
                    }
                    status->set_text(std::to_string(rs.size()) + " tasks across " +
                                     std::to_string(ordered.size()) + " agents");
                });
            }
            async->dispatcher.emit();
        });
    };
    (*reload)();
    win->present();
}

void HiveWindow::on_new_agent() {
    show_agent_dialog(nullptr);
}

// Shared create/edit dialog. existing == nullptr → create mode; otherwise the
// dialog is prefilled from the roster agent and OK PATCHes /api/agents/:id.
void HiveWindow::show_agent_dialog(const nlohmann::json* existing) {
    const bool editing = existing != nullptr;
    const nlohmann::json existing_copy = editing ? *existing : nlohmann::json::object();
    set_status("Loading agent options…");
    run_async([this, async = async_, editing, existing_copy] {
        nlohmann::json workers_data = nlohmann::json::object();
        nlohmann::json templates_data = nlohmann::json::object();
        try { workers_data = async->api.list_workers(); } catch (...) {}
        try { templates_data = async->api.templates(); } catch (...) {}
        {
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back(
                [this, editing, existing_copy,
                 workers_data, templates_data] {
                    if (!alive_) return;
                    set_status("");
                    const nlohmann::json* existing =
                        editing ? &existing_copy : nullptr;
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    const char* title = editing ? "Edit agent" : "New agent";
    dialog->set_title(title);
    install_dialog_titlebar(*dialog, title);
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    dialog->add_button(editing ? "Save" : "Create", Gtk::ResponseType::OK);
    dialog->set_default_response(Gtk::ResponseType::OK);

    auto* grid = Gtk::make_managed<Gtk::Grid>();
    grid->set_margin(12);
    grid->set_row_spacing(8);
    grid->set_column_spacing(8);

    auto* name = Gtk::make_managed<Gtk::Entry>();
    name->set_placeholder_text("Name (e.g. Nova)");
    auto* role = Gtk::make_managed<Gtk::Entry>();
    role->set_placeholder_text("Role (e.g. research assistant)");
    if (existing) {
        name->set_text(existing->value("name", ""));
        role->set_text(existing->value("role", ""));
    }
    // Phase 30: worker placement. Query the enrolled hive-workers and offer
    // the ONLINE ones as execution targets. An offline rig can't start a
    // container, so it is hidden from the list — and when no worker is
    // online at all, the row is omitted entirely (creation stays local).
    // Exception: when editing an agent that already lives on a worker that
    // has since gone offline, that worker is shown flagged "(offline)" so
    // the agent can be moved back to the server.
    struct WorkerEntry { std::string name; bool online; std::string caps; };
    std::vector<WorkerEntry> all_workers;
    try {
        for (auto& w : workers_data.value("workers", nlohmann::json::array())) {
            // /api/workers returns "caps" as a JSON OBJECT (the hub parses the
            // stored string before serialising). value("caps", "{}") THROWS
            // type_error on that — and the catch below then silently hid the
            // whole worker row, so no worker (not even a lone online one)
            // could be selected. Accept either shape and normalise to string.
            std::string caps = "{}";
            if (w.contains("caps"))
                caps = w["caps"].is_string() ? w["caps"].get<std::string>()
                                             : w["caps"].dump();
            all_workers.push_back({w.value("name", ""), w.value("online", false),
                                   std::move(caps)});
        }
    } catch (...) { /* server unreachable — worker row stays hidden */ }
    const std::string cur_worker =
        existing ? existing->value("worker", "") : "";
    auto* worker_names = new std::vector<std::string>();  // dialog lifetime
    auto* worker = Gtk::make_managed<Gtk::DropDown>();
    {
        std::vector<Glib::ustring> items;
        // v2 fix (2026-08-30): no "local" entry -- the hub cannot run
        // agents itself; only enrolled workers are valid placements.
        // (Creating on "local" produced a zombie agent stuck at (init).)
        for (auto& w : all_workers) {
            if (!w.online && w.name != cur_worker) continue;
            worker_names->push_back(w.name);
            items.push_back(w.online ? w.name : w.name + "  (offline)");
        }
        worker->set_model(Gtk::StringList::create(items));
        guint sel = 0;
        for (size_t i = 0; i < worker_names->size(); ++i)
            if ((*worker_names)[i] == cur_worker) { sel = (guint)i; break; }
        worker->set_selected(sel);
    }
    const bool show_worker_row = !worker_names->empty();

    // Phase 35+72: agent TYPE — the dialog's first choice. Standard and
    // GPU workhorse are containers; Host is bare-metal with sudo. GPU is
    // only offered when the selected worker advertises a gpu cap, Host
    // only with a host_agents cap (hello frame) — the hub enforces both.
    // The list is REBUILT on worker change; type_vals maps row -> value.
    const bool was_host = existing && existing->value("host_agent", false);
    auto* type_dd = Gtk::make_managed<Gtk::DropDown>();
    auto* type_vals = new std::vector<std::string>();   // dialog lifetime
    const std::string cur_type = editing ? existing->value("type", "") : "";
    auto worker_has_cap = [all_workers](const std::string& wname,
                                        const char* key) {
        for (auto& w : all_workers) {
            if (w.name != wname) continue;
            try {
                auto c = nlohmann::json::parse(w.caps);
                return c.is_object() && c.contains(key);
            } catch (...) { return false; }
        }
        return false;
    };
    auto rebuild_types = [type_dd, type_vals, worker, worker_names,
                          worker_has_cap, was_host] {
        const auto sel = worker->get_selected();
        const std::string wname =
            sel < worker_names->size() ? (*worker_names)[sel] : "";
        const std::string prev =
            type_dd->get_selected() < type_vals->size()
                ? (*type_vals)[type_dd->get_selected()] : "";
        std::vector<Glib::ustring> items;
        type_vals->clear();
        items.push_back("Standard Container");
        type_vals->push_back("");
        if (worker_has_cap(wname, "gpu")) {
            items.push_back("GPU Container (render/compute)");
            type_vals->push_back("gpu");
        }
        if (worker_has_cap(wname, "host_agents") || was_host) {
            // The ⚠ flags the danger BEFORE selection; the red warning
            // block below the form does the heavy lifting after it.
            items.push_back("Bare-Metal ⚠ (host — sudo, NO sandbox)");
            type_vals->push_back("host");
        }
        type_dd->set_model(Gtk::StringList::create(items));
        guint pick = 0;
        for (size_t i = 0; i < type_vals->size(); ++i)
            if ((*type_vals)[i] == prev) { pick = (guint)i; break; }
        type_dd->set_selected(pick);
    };
    worker->property_selected().signal_changed().connect(
        [rebuild_types] { rebuild_types(); });
    rebuild_types();   // initial list for the preselected worker
    // Edit-mode preselect: the host flag wins over the gpu type.
    const std::string want_type = was_host ? "host" : cur_type;
    if (!want_type.empty())
        for (size_t i = 0; i < type_vals->size(); ++i)
            if ((*type_vals)[i] == want_type) {
                type_dd->set_selected((guint)i);
                break;
            }

    // Phase 69: per-agent container resource caps. Blank = worker default
    // (4g / 2 cpus). Edit semantics mirror the web UI: clearing a
    // previously-set value resets it to the worker default.
    auto* memory_entry = Gtk::make_managed<Gtk::Entry>();
    memory_entry->set_placeholder_text("worker default (4g) — e.g. 32g, 1536m");
    const std::string cur_memory = editing ? existing->value("memory", "") : "";
    if (!cur_memory.empty()) memory_entry->set_text(cur_memory);
    auto* cpus_entry = Gtk::make_managed<Gtk::Entry>();
    cpus_entry->set_placeholder_text("worker default (2) — e.g. 12, 1.5");
    const double cur_cpus = editing ? existing->value("cpus", 0.0) : 0.0;
    if (cur_cpus > 0) {
        char buf[32];
        snprintf(buf, sizeof buf, "%.4g", cur_cpus);
        cpus_entry->set_text(buf);
    }
    auto* host_ports_entry = Gtk::make_managed<Gtk::Entry>();
    host_ports_entry->set_placeholder_text("blank = none; e.g. 8090, 8188, 8765");
    host_ports_entry->set_tooltip_text(
        "Outbound TCP services on this agent worker's host loopback only. "
        "Changing this list recreates the container. No public inbound ports, "
        "UDP, DNS, API keys, or free-form network options.");
    if (editing && existing->contains("host_tcp_ports") &&
        (*existing)["host_tcp_ports"].is_array()) {
        std::string ports;
        for (const auto& value : (*existing)["host_tcp_ports"]) {
            if (!value.is_number_integer()) continue;
            if (!ports.empty()) ports += ", ";
            ports += std::to_string(value.get<unsigned int>());
        }
        host_ports_entry->set_text(ports);
    }

    // Host is a runtime type; show its warning only while selected.
    auto* host_warn = Gtk::make_managed<Gtk::Label>(
        "⚠ HOST AGENT: runs DIRECTLY on the worker machine as a real user "
        "with passwordless sudo — NO container, NO sandbox. It can install "
        "software, modify system files, and DESTROY the machine — through "
        "error, hallucination, or prompt injection. Only use this on a "
        "machine you don't mind losing.");
    host_warn->set_wrap(true);
    // A wrapped label's natural width is its full unwrapped text unless
    // capped; without this, Host mode makes the whole dialog ~2000 px wide.
    host_warn->set_max_width_chars(64);
    host_warn->set_xalign(0);
    host_warn->add_css_class("error-label");

    // Avatar picker: the 20 department-head SVGs (10 depts x male/female).
    // "Auto" (default) hashes the agent name into the set. ToggleButton
    // group = radio behavior. Layout: full-width Auto row, then dept pairs
    // side by side, two departments per row.
    auto* avatar_grid = Gtk::make_managed<Gtk::Grid>();
    avatar_grid->set_column_spacing(6);
    avatar_grid->set_row_spacing(6);
    auto* chosen_avatar = new std::string(
        existing ? existing->value("avatar", "") : "");   // freed in response lambda
    auto* avatar_tiles = new std::vector<
        std::pair<std::string, Gtk::ToggleButton*>>();    // freed likewise
    Gtk::ToggleButton* group_leader = nullptr;
    auto add_tile = [&](const std::string& val, Gtk::Widget* content,
                        const std::string& tip, int col, int row, int width = 1) {
        auto* b = Gtk::make_managed<Gtk::ToggleButton>();
        b->set_child(*content);
        b->add_css_class("avatar-pick");
        b->set_tooltip_text(tip);
        avatar_tiles->push_back({val, b});
        if (!group_leader) { group_leader = b; if (chosen_avatar->empty()) b->set_active(true); }
        else { b->set_group(*group_leader); if (val == *chosen_avatar) b->set_active(true); }
        b->signal_toggled().connect([b, chosen_avatar, val] {
            if (b->get_active()) *chosen_avatar = val;
        });
        avatar_grid->attach(*b, col, row, width);
    };
    {
        auto* lbl = Gtk::make_managed<Gtk::Label>("Auto  —  pick from the agent's name");
        lbl->add_css_class("avatar-pick-auto");
        add_tile("", lbl, "Auto  —  pick an avatar based on the agent's name",
                 0, 0, 4);
    }
    // "it-support-female" -> "IT Support (female)"
    auto pretty = [](const std::string& v) {
        std::string p = v;
        bool female = false;
        if (p.size() > 7 && p.compare(p.size() - 7, 7, "-female") == 0) {
            female = true;
            p.resize(p.size() - 7);
        }
        for (auto& c : p) if (c == '-') c = ' ';
        if (p == "it support") p = "IT Support";
        else if (!p.empty()) p[0] = (char)std::toupper((unsigned char)p[0]);
        return female ? p + " (female)" : p + " (male)";
    };
    const auto& avatars = avatar_names();
    for (size_t i = 0; i < avatars.size(); ++i) {
        auto* img = Gtk::make_managed<Gtk::Image>();
        img->set(avatar_pixbuf(avatars[i], 64));
        img->set_pixel_size(32);
        // pairs stay together: cols 0-1 = dept A, cols 2-3 = dept B
        add_tile(avatars[i], img, pretty(avatars[i]),
                 (int)(i % 4), (int)(1 + i / 4));
    }

    // Phase 19: teammate templates — pick one to pre-fill the form.
    auto* templates_json = new nlohmann::json(nlohmann::json::array());
    if (!editing) {
        try { *templates_json =
                  templates_data.value("templates", nlohmann::json::array()); }
        catch (...) { /* offline — dropdown stays "(blank)" */ }
    }
    std::vector<Glib::ustring> tpl_items{"(blank)"};
    for (auto& t : *templates_json)
        tpl_items.push_back(t.value("name", "") + "  —  template");
    auto* tpl = Gtk::make_managed<Gtk::DropDown>(
        Gtk::StringList::create(tpl_items));
    tpl->property_selected().signal_changed().connect(
        [tpl, templates_json, name, role, chosen_avatar, avatar_tiles] {
            const auto sel = tpl->get_selected();
            if (sel == 0 || sel > templates_json->size()) return;
            const auto& t = (*templates_json)[sel - 1];
            name->set_text(t.value("name", ""));
            role->set_text(t.value("role", ""));
            const std::string av = t.value("avatar", "");
            *chosen_avatar = av;
            for (auto& pr : *avatar_tiles)
                if (pr.first == av) { pr.second->set_active(true); break; }
        });

    auto add_row = [grid](const char* label, Gtk::Widget* w, int row) {
        auto* l = Gtk::make_managed<Gtk::Label>(label);
        l->set_halign(Gtk::Align::END);
        grid->attach(*l, 0, row);
        w->set_hexpand(true);
        grid->attach(*w, 1, row);
        return l;
    };
    int row_i = 0;
    if (!editing) add_row("Template", tpl, row_i++);
    Gtk::Label* mem_lbl = nullptr;
    Gtk::Label* cpu_lbl = nullptr;
    Gtk::Label* host_ports_lbl = nullptr;
    if (show_worker_row) {
        add_row("Worker", worker, row_i++);  // FIRST: Type depends on it
        add_row("Type", type_dd, row_i++);
    }
    add_row("Name", name, row_i++);
    add_row("Role", role, row_i++);
    auto* cli_editor = Gtk::make_managed<CliEditor>(existing_copy);
    add_row("Engine", &cli_editor->engine, row_i++);
    grid->attach(*cli_editor, 1, row_i++);
    if (show_worker_row) {
        mem_lbl = add_row("Memory cap", memory_entry, row_i++);  // Phase 69
        cpu_lbl = add_row("CPU cap", cpus_entry, row_i++);       // Phase 69
        host_ports_lbl = add_row("Host TCP ports", host_ports_entry, row_i++);
    }
    else if (!editing) {
        // No worker online: creation is impossible (the hub rejects unknown
        // workers) -- explain and disable OK.
        auto* nowork = Gtk::make_managed<Gtk::Label>(
            "No hive-worker online - enroll or connect one first");
        nowork->add_css_class("dim-label");
        nowork->set_hexpand(true);
        add_row("Worker", nowork, row_i++);
        dialog->set_response_sensitive((int)Gtk::ResponseType::OK, false);
    }
    // (no Workspace row — always containerized)
    add_row("Avatar", avatar_grid, row_i++);
    grid->attach(*host_warn, 1, row_i);
    ++row_i;

    // Type-driven visibility. Host selected -> warning shown and the
    // container-only Memory/CPU rows
    // hidden (meaningless off-container). Worker switches rebuild the
    // type list, whose set_selected refires this via property_selected.
    auto refresh_type_ui = [type_dd, type_vals, host_warn,
                            memory_entry, cpus_entry, mem_lbl, cpu_lbl,
                            host_ports_entry, host_ports_lbl] {
        const bool host = type_dd->get_selected() < type_vals->size() &&
                          (*type_vals)[type_dd->get_selected()] == "host";
        host_warn->set_visible(host);
        memory_entry->set_visible(!host);
        cpus_entry->set_visible(!host);
        if (mem_lbl) mem_lbl->set_visible(!host);
        if (cpu_lbl) cpu_lbl->set_visible(!host);
        host_ports_entry->set_visible(!host);
        if (host_ports_lbl) host_ports_lbl->set_visible(!host);
    };
    type_dd->property_selected().signal_changed().connect(refresh_type_ui);
    refresh_type_ui();   // initial state (Host preselected when editing)

    auto* scroller = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroller->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroller->set_max_content_height(660);
    scroller->set_propagate_natural_height(true);
    scroller->set_child(*grid);
    dialog->get_content_area()->append(*scroller);
    auto* validation = Gtk::make_managed<Gtk::Label>();
    validation->set_wrap(true);
    validation->add_css_class("error");
    validation->set_visible(false);
    dialog->get_content_area()->append(*validation);
    const std::string edit_id = editing ? existing->value("id", "") : "";
    dialog->signal_response().connect([this, dialog, name, role, worker, worker_names, chosen_avatar, edit_id, templates_json, avatar_tiles, type_dd, type_vals, cur_type, memory_entry, cpus_entry, cur_memory, cur_cpus, editing, cli_editor, was_host, host_ports_entry, validation](int r) {
        if (r == (int)Gtk::ResponseType::OK) {
            std::string n = name->get_text();
            if (!n.empty()) {
                std::string ws = "shared";
                auto cli = cli_editor->profile();
                if (cli.is_object() && !cli.empty()) {
                    if (cli["model"] == "" && cli["effort"] != "") {
                        validation->set_text("Choose a CLI model before setting effort.");
                        validation->set_visible(true);
                        return;
                    }
                }
                const auto wsel = worker->get_selected();
                const std::string wk = wsel < worker_names->size() ? (*worker_names)[wsel] : "";
                const std::string av = *chosen_avatar;
                // Phase 35+72: the Type list carries values in parallel
                // ("" standard / "gpu" / "host"). Host is its own flag,
                // so ty stays "" for it; Standard after gpu = "default"
                // (clears).
                const std::string tval =
                    type_dd->get_selected() < type_vals->size()
                        ? (*type_vals)[type_dd->get_selected()] : "";
                const std::string ty =
                    tval == "gpu" ? "gpu"
                    : tval == "host" ? ""
                    : (!cur_type.empty() ? "default" : "");
                // Phase 69: blank on create = worker default; blank on
                // edit with a previously-set value = explicit reset
                // ("default" / 0). Garbage cpus text = keep (-1).
                const std::string mem_in = memory_entry->get_text();
                std::string mem = mem_in;
                if (mem.empty() && editing && !cur_memory.empty())
                    mem = "default";
                double cp = -1;   // keep/default
                const std::string cpu_in = cpus_entry->get_text();
                if (!cpu_in.empty()) {
                    try { cp = std::stod(cpu_in); }
                    catch (...) { cp = -1; }
                    if (cp < 0) cp = -1;
                } else if (editing && cur_cpus > 0) {
                    cp = 0;   // cleared -> reset to worker default
                }
                if (tval == "host") {
                    // container caps are meaningless off-container:
                    // hidden rows reset any previously-set values
                    if (editing && !cur_memory.empty()) mem = "default";
                    if (editing && cur_cpus > 0) cp = 0;
                }
                int host = tval == "host" ? 1 : (was_host ? 0 : -1);
                hivemind::HostTcpPorts host_ports;
                if (tval != "host") {
                    const std::string input = host_ports_entry->get_text();
                    for (std::size_t pos = 0; pos <= input.size();) {
                        const auto comma = input.find(',', pos);
                        auto token = input.substr(pos, comma == std::string::npos
                                                             ? comma : comma - pos);
                        const auto first = token.find_first_not_of(" \t\r\n");
                        const auto last = token.find_last_not_of(" \t\r\n");
                        if (first != std::string::npos) {
                            token = token.substr(first, last - first + 1);
                            unsigned int port = 0;
                            const auto [end, ec] = std::from_chars(
                                token.data(), token.data() + token.size(), port);
                            if (ec != std::errc{} ||
                                end != token.data() + token.size() ||
                                port < 1 || port > 65535) {
                                validation->set_text(
                                    "Host TCP ports must be comma-separated integers from 1 to 65535.");
                                validation->set_visible(true);
                                return;
                            }
                            host_ports.push_back(static_cast<std::uint16_t>(port));
                        }
                        if (comma == std::string::npos) break;
                        pos = comma + 1;
                    }
                    if (host_ports.size() > hivemind::kMaxHostTcpPorts) {
                        validation->set_text("At most 64 host TCP ports are allowed.");
                        validation->set_visible(true);
                        return;
                    }
                    host_ports = hivemind::normalize_host_tcp_ports(std::move(host_ports));
                }
                delete chosen_avatar;
                delete worker_names;
                delete templates_json;
                delete avatar_tiles;
                delete type_vals;
                run_async([this, async = async_, n, r2 = role->get_text().raw(),
                           ws, av, wk, ty, edit_id,
                           mem, cp, host, host_ports, cli] {
                    if (edit_id.empty())
                        async->api.create_agent(n, r2, ws, av, wk, ty, mem, cp,
                                          host, host_ports, cli);
                    else
                        async->api.update_agent(edit_id, n, r2, ws, av, wk, ty, mem, cp,
                                          host, host_ports, cli);
                    {
                        std::lock_guard<std::mutex> lk(async->queue_m);
                        async->done_queue.push_back([this, async] { if (alive_) refresh_all(); });
                    }
                    async->dispatcher.emit();
                });
            }
        }
        if (r != (int)Gtk::ResponseType::OK) {
            delete chosen_avatar;
            delete worker_names;
            delete templates_json;
            delete avatar_tiles;
            delete type_vals;
        }
        dialog->destroy();
    });
    dialog->present();

                });
        }
    });
}

void HiveWindow::on_new_thread() {
    if (agents_.empty()) { set_status("Create an agent first"); return; }
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title("New thread");
    install_dialog_titlebar(*dialog, "New thread");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    auto* create_btn = dialog->add_button("Create", Gtk::ResponseType::OK);
    create_btn->add_css_class("suggested-action");
    create_btn->set_sensitive(false);   // needs >= 1 participant

    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    box->set_margin(12);
    box->set_spacing(8);
    auto* title = Gtk::make_managed<Gtk::Entry>();
    title->set_placeholder_text("Title (optional)");
    box->append(*title);
    box->append(*Gtk::make_managed<Gtk::Label>("Participants:"));

    auto* err = Gtk::make_managed<Gtk::Label>("Select at least one agent");
    err->add_css_class("error");
    err->set_visible(false);
    box->append(*err);

    std::vector<std::pair<Gtk::CheckButton*, std::string>> picks;
    for (auto& a : agents_) {
        auto* cb = Gtk::make_managed<Gtk::CheckButton>(a.value("name", "?"));
        box->append(*cb);
        picks.emplace_back(cb, a.value("id", ""));
    }
    // Enable Create only once at least one participant is checked.
    for (auto& [cb, id] : picks)
        // NB: capture picks BY VALUE — on_new_thread returns right after
        // present(), so a reference capture dangles the moment a checkbox
        // toggles (use-after-scope crash).
        cb->signal_toggled().connect([create_btn, err, picks] {
            bool any = false;
            for (auto& [b, i] : picks) any = any || b->get_active();
            create_btn->set_sensitive(any);
            if (any) err->set_visible(false);
        });
    dialog->get_content_area()->append(*box);
    dialog->signal_response().connect([this, dialog, title, picks](int r) {
        if (r == (int)Gtk::ResponseType::OK) {
            std::vector<std::string> ids;
            for (auto& [cb, id] : picks)
                if (cb->get_active()) ids.push_back(id);
            if (!ids.empty()) {
                run_async([this, async = async_, t = title->get_text().raw(), ids] {
                    json nt = async->api.create_thread(t, ids);
                    {
                        std::lock_guard<std::mutex> lk(async->queue_m);
                        async->done_queue.push_back([this, async, nt] {
                            if (!alive_) return;
                            show_sidebar();
                            activate_conversation(nt.at("id").get<std::string>());
                            refresh_threads();
                        });
                    }
                    async->dispatcher.emit();
                });
            }
        }
        dialog->destroy();
    });
    dialog->present();
}

// Phase 57: agent-context-menu Stop — cancels the agent's live turn(s)
// in whatever thread it's working in (the old title-bar button cancelled
// the whole THREAD, which was confusing in shared threads).
void HiveWindow::on_stop_agent(const nlohmann::json& agent) {
    const std::string id = agent.value("id", "");
    const std::string name = agent.value("name", id);
    if (id.empty()) return;
    set_status("Cancelling " + name + "\u2026");
    run_async([this, async = async_, id, name] {
        int cancelled = 0;
        try {
            cancelled = async->api.cancel_agent(id).value("cancelled", 0);
        } catch (...) {}
        std::lock_guard<std::mutex> lk(async->queue_m);
                async->done_queue.push_back([this, async, name, cancelled] {
            if (!alive_) return;
            set_status(cancelled > 0
                ? "Cancel sent to " + name
                : name + " wasn\u2019t working");
        });
        async->dispatcher.emit();
    });
}

// Phase 56: right-click a thread row → context menu (Clear / Delete).
void HiveWindow::show_thread_menu(Gtk::Widget& anchor,
                                  const nlohmann::json& thread,
                                  double x, double y) {
    const std::string tid = thread.value("id", "");
    if (tid.empty()) return;
    auto* pop = Gtk::make_managed<Gtk::Popover>();
    pop->set_has_arrow(false);
    pop->set_autohide(true);
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    box->set_margin(4);
    auto mk = [&](const char* label, const char* css,
                  std::function<void()> fn) {
        auto* b = Gtk::make_managed<Gtk::Button>(label);
        b->set_has_frame(false);
        b->add_css_class("hv-menu-item");
        if (css) b->add_css_class(css);
        b->signal_clicked().connect([pop, fn = std::move(fn)] {
            pop->popdown();
            fn();
        });
        box->append(*b);
    };
    const std::string title = thread.value("title", "");
    mk("\U0001F9F9 Clear history\u2026", nullptr,
       [this, tid, title] { on_clear_thread(tid, title); });
    // Phase 67: Move to group (folders — one group per thread). Lists
    // every custom group AND the three smart buckets, so a mis-tagged
    // thread (e.g. a routine stuck with dm kind) can be forced where
    // it belongs; ✓ marks the current bucket.
    {
        const std::string cur = thread_bucket_id(thread);
        auto mk_move = [&](const std::string& bid, const std::string& name) {
            const std::string label =
                (bid == cur ? "\u2713 " : "   ") + name;
            mk(label.c_str(), nullptr,
               [this, tid, bid] { move_thread_to(tid, bid); });
        };
        auto* lbl = Gtk::make_managed<Gtk::Label>("Move to group");
        lbl->add_css_class("hv-group-meta");
        lbl->set_halign(Gtk::Align::START);
        lbl->set_margin(4);
        box->append(*lbl);
        for (auto& g : thread_groups_) {
            const std::string gid = g.value("id", "");
            // An empty bid would falsely match unbucketed threads in
            // the checkmark comparison.
            if (gid.empty()) continue;
            mk_move(gid, "\U0001F4C1 " + g.value("name", ""));
        }
        mk("\u2795 New group\u2026", nullptr,
           [this, tid] { show_group_name_dialog("New group", "", "", tid); });
        // Smart buckets — hub-derived defaults, forceable per thread.
        mk_move("smart:you", "You & agents");
        mk_move("smart:chatter", "Agent chatter");
        mk_move("smart:routines", "Routines");
        mk("\u21A9 Smart default", nullptr,
           [this, tid] { move_thread_to(tid, ""); });
    }
    mk("\U0001F5D1 Delete thread\u2026", "destructive-action",
       [this, tid] { on_delete_thread(tid); });
    pop->set_child(*box);
    pop->set_parent(anchor);
    Gdk::Rectangle rect((int)x, (int)y, 1, 1);
    pop->set_pointing_to(rect);
    pop->signal_closed().connect([pop] { pop->unparent(); });
    pop->popup();
}

void HiveWindow::on_clear_thread(const std::string& thread_id,
                                 const std::string& title) {
    if (thread_id.empty()) return;
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title("Clear thread history?");
    install_dialog_titlebar(*dialog, "Clear thread history?");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    auto* clr = dialog->add_button("Clear", Gtk::ResponseType::OK);
    clr->add_css_class("destructive-action");
    auto* lbl = Gtk::make_managed<Gtk::Label>(
        "Clear every message in \u201C" + (title.empty() ? "this thread" : title) +
        "\u201D? The thread stays; the history is gone for good.");
    lbl->set_margin(18);
    lbl->set_wrap(true);
    lbl->set_max_width_chars(42);
    dialog->get_content_area()->append(*lbl);
    const std::string tid = thread_id;
    dialog->signal_response().connect([this, dialog, tid](int r) {
        dialog->destroy();
        if (r != Gtk::ResponseType::OK) return;
        run_async([this, async = async_, tid] {
            async->api.clear_thread(tid);
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, tid] {
                if (!alive_) return;
                // No activity left — any unread dot for it dies too.
                last_seen_activity_.erase(tid);
                if (current_thread_ == tid) {
                    // Open view on the cleared thread: wipe it back to
                    // the empty state (thread itself survives).
                    last_message_id_.clear();
                    rendered_msg_ids_.clear();
                    rendered_.clear();
                    while (auto* ch = messages_box_.get_first_child())
                        messages_box_.remove(*ch);
                    live_row_ = nullptr; live_label_ = nullptr;
                    live_agent_key_.clear();
                    load_earlier_btn_ = nullptr; has_more_history_ = false;
                    oldest_message_id_.clear(); loading_earlier_ = false;
                    poll_chat();
                }
                refresh_threads();
            });
            async->dispatcher.emit();
        });
    });
    dialog->present();
}

void HiveWindow::on_delete_thread(const std::string& thread_id) {
    if (thread_id.empty()) return;
    auto* dialog = Gtk::make_managed<Gtk::Dialog>();
    dialog->set_title("Delete thread?");
    install_dialog_titlebar(*dialog, "Delete thread?");
    dialog->set_transient_for(*this);
    dialog->set_modal(true);
    dialog->add_button("Cancel", Gtk::ResponseType::CANCEL);
    auto* del = dialog->add_button("Delete", Gtk::ResponseType::OK);
    del->add_css_class("destructive-action");
    auto* lbl = Gtk::make_managed<Gtk::Label>(
        "Delete this thread and all its messages? This cannot be undone.");
    lbl->set_margin(18);
    lbl->set_wrap(true);
    lbl->set_max_width_chars(42);
    dialog->get_content_area()->append(*lbl);
    std::string tid = thread_id;
    dialog->signal_response().connect([this, dialog, tid](int r) {
        dialog->destroy();
        if (r != Gtk::ResponseType::OK) return;
        run_async([this, async = async_, tid] {
            async->api.delete_thread(tid);
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async, tid] {
                if (!alive_) return;
                if (current_thread_ == tid) {
                    current_thread_.clear();
                    update_usage_bar();
                    current_dm_agent_.clear();  // the DM is gone — re-clicking
                                                // the agent must recreate it
                    last_message_id_.clear();
                    rendered_msg_ids_.clear();
                    while (auto* ch = messages_box_.get_first_child())
                        messages_box_.remove(*ch);
                    rendered_.clear();
                }
                refresh_threads();
            });
            async->dispatcher.emit();
        });
    });
    dialog->present();
}


// ── UiApi hooks (Phase 11.5) ────────────────────────────────────────────────
// Called from OmniNet worker threads; invoke_on_ui marshals onto the GTK
// main loop so widget access stays single-threaded.

nlohmann::json HiveWindow::invoke_on_ui(std::function<nlohmann::json()> fn) {
    auto p = std::make_shared<std::promise<nlohmann::json>>();
    auto fut = p->get_future();
    {
        std::lock_guard<std::mutex> lk(queue_m_);
        done_queue_.push_back([this, fn = std::move(fn), p]() mutable {
            if (!alive_) { p->set_value({{"error", "window closed"}}); return; }
            try { p->set_value(fn()); }
            catch (const std::exception& e) { p->set_value({{"error", e.what()}}); }
        });
    }
    dispatcher_.emit();
    return fut.get();
}

nlohmann::json HiveWindow::ui_state() {
    return invoke_on_ui([this] {
        return nlohmann::json{
            {"current_thread", current_thread_},
            {"busy", thread_busy_},
            {"status", std::string{status_label_.get_text()}},
            {"usage_bar", std::string{usage_label_.get_text()}},
            {"agents", agents_},
            {"threads", threads_},
            {"thread_groups", thread_groups_},
            {"rendered_count", rendered_.size()},
            {"entry_sensitive", entry_.get_sensitive()},
            {"entry_text", std::string{entry_.get_text()}},
            {"send_sensitive", send_btn_.get_sensitive()},
            {"sending_threads", sending_threads_},
            {"current_dm_agent", current_dm_agent_},
            {"opening_dm_agent", opening_dm_agent_},
            {"attach_sensitive", attach_btn_.get_sensitive()},
            {"pending_attachments", pending_attachments_.size()},
            {"upload_in_flight", upload_in_flight_},
            {"upload_preparing", upload_preparing_},
            {"attach_row_visible", attach_row_.get_visible()},
            {"attach_label", std::string{attach_label_.get_text()}},
            {"connected", !api_.api_key().empty()},
            {"voice_mode", voice_ != nullptr},
            {"voice_available", voice_available_},
            {"voice_shortcut_active", voice_shortcuts_ &&
                                           voice_shortcuts_->bound()},
            {"voice_shortcut", voice_shortcuts_
                ? "<Super><Alt>BackSpace" : ""},
            {"voice_agent", voice_ ? voice_->debugAgentName() : ""},
            {"voice_phase", voice_ ? voice_->debugPhaseName() : ""},
            {"voice_status", voice_ ? voice_->debugStatusText() : ""},
            {"voice_agent_busy", voice_ && voice_->debugAgentBusy()},
            {"voice_cancel_visible", voice_ && voice_->debugCancelVisible()},
            {"voice_talk_sensitive", voice_ && voice_->debugTalkSensitive()},
            {"voice_talk_label", voice_ ? voice_->debugTalkLabel() : ""},
            {"voice_turn_done", voice_ && voice_->debugTurnDone()},
            {"voice_tts_outstanding", voice_ ? voice_->debugTtsOutstanding() : 0},
            {"voice_tts_speaking", voice_ && voice_->debugTtsSpeaking()},
            {"chat_tts_outstanding", chat_tts_ ? chat_tts_->outstanding() : 0},
            {"chat_tts_speaking", chat_tts_ && chat_tts_->speaking()},
            {"chat_tts_button_active", chat_speak_button_ != nullptr},
            {"master_volume", hv::masterVolume()},
            {"master_muted", hv::masterMuted()},
            {"master_gain", hv::masterGain()},
            {"volume_popover_visible", volume_popover_.get_visible()},
            {"voice_shortcut_activations", voice_shortcut_activations_},
            {"sidebar_visible", left_stack_.get_visible_child_name() == "sidebar"},
            {"chat_visible", chat_box_.get_visible()},
            {"dark_mode", dark_mode_},
            {"high_contrast", high_contrast_},
            {"app_color_scheme", dark_mode_ ? "dark" : "light"},
            {"gtk_theme", Gtk::Settings::get_default()
                ->property_gtk_theme_name().get_value()},
            {"interface_color_scheme", static_cast<int>(
                Gtk::Settings::get_default()
                    ->property_gtk_interface_color_scheme().get_value())},
            {"window_fg", [this] {
                return std::string{chat_box_.get_color().to_string().c_str()};
            }()},
            {"voice_fg", [this] {
                return voice_
                    ? std::string{voice_->get_color().to_string().c_str()}
                    : std::string{};
            }()},
            // Rendered roster rows in visual order: worker group headers
            // (with online/collapsed flags) interleaved with agent rows.
            {"roster_rows", [this] {
                nlohmann::json rows = nlohmann::json::array();
                for (int i = 0; auto* row = roster_list_.get_row_at_index(i); ++i) {
                    if (auto* id = static_cast<std::string*>(
                            row->get_data("agent_id"))) {
                        rows.push_back({{"type", "agent"}, {"id", *id},
                            {"offline", row->has_css_class("hv-offline")}});
                    } else if (auto* w = static_cast<std::string*>(
                            row->get_data("worker_name"))) {
                        bool online = false;
                        for (auto& wi : workers_)
                            if (wi.value("name", "") == *w)
                                online = wi.value("online", false);
                        rows.push_back({{"type", "worker"}, {"name", *w},
                            {"online", online},
                            {"collapsed",
                             collapsed_workers_.count(*w) > 0}});
                    }
                }
                return rows;
            }()},
        };
    });
}

nlohmann::json HiveWindow::ui_messages() {
    // note: json{vec} would wrap in an extra array — copy-construct instead
    return invoke_on_ui([this] { return nlohmann::json(rendered_); });
}

nlohmann::json HiveWindow::ui_create_thread(const std::string& title,
                                            const std::vector<std::string>& ids) {
    // Network call off the GTK thread, UI update marshalled — same code as
    // the New-thread dialog's OK handler.
    json nt = api_.create_thread(title, ids, /*reuse_dm=*/false);
    std::string new_id = nt.value("id", "");
    return invoke_on_ui([this, nt, new_id] {
        show_sidebar();
        activate_conversation(new_id);
        refresh_threads();
        return nt;
    });
}

nlohmann::json HiveWindow::ui_select_thread(const std::string& id) {
    return invoke_on_ui([this, id] {
        for (auto& t : threads_) {
            if (t.value("id", "") == id) {
                show_sidebar();
                activate_conversation(id);
                return nlohmann::json{{"selected", id}};
            }
        }
        return nlohmann::json{{"error", "thread not found: " + id}};
    });
}

nlohmann::json HiveWindow::ui_select_agent(const std::string& name_or_id) {
    return invoke_on_ui([this, name_or_id] {
        // Resolve display names (how agents/users refer to each other).
        std::string id = name_or_id;
        for (auto& a : agents_)
            if (a.value("name", "") == name_or_id) {
                id = a.value("id", "");
                break;
            }
        // Explicit UiApi activation follows the same path as a primary click.
        for (auto* child = roster_list_.get_first_child(); child;
             child = child->get_next_sibling()) {
            auto* row = dynamic_cast<Gtk::ListBoxRow*>(child);
            if (!row) continue;
            auto* aid = static_cast<std::string*>(row->get_data("agent_id"));
            if (aid && *aid == id) {
                roster_list_.select_row(*row);
                activate_agent_row(row);
                return nlohmann::json{{"selected", id}};
            }
        }
        return nlohmann::json{{"error", "agent not found: " + name_or_id}};
    });
}

nlohmann::json HiveWindow::ui_voice_back() {
    return invoke_on_ui([this] {
        const bool was_open = voice_ != nullptr;
        show_sidebar();
        return nlohmann::json{{"voice_mode", false},
                              {"was_open", was_open},
                              {"current_thread", current_thread_}};
    });
}

nlohmann::json HiveWindow::ui_set_master_volume(double volume, bool muted) {
    return invoke_on_ui([this, volume, muted] {
        // Drive the real controls so their ordinary GTK callbacks run.
        volume_scale_.set_value(std::clamp(volume, 0.0, 1.0) * 100.0);
        volume_mute_.set_active(muted);
        sync_master_volume_ui();
        return nlohmann::json{{"volume", hv::masterVolume()},
                              {"muted", hv::masterMuted()},
                              {"gain", hv::masterGain()}};
    });
}

nlohmann::json HiveWindow::ui_send(const std::string& body) {
    return invoke_on_ui([this, body] {
        if (current_thread_.empty())
            return nlohmann::json{{"error", "no thread selected"}};
        entry_.set_text(body);
        if (!on_send())  // exact button/Enter path, including all guards
            return nlohmann::json{{"error", std::string{status_label_.get_text()}}};
        return nlohmann::json{{"sent", true}, {"thread", current_thread_}};
    });
}

nlohmann::json HiveWindow::ui_attach(const std::string& path) {
    return invoke_on_ui([this, path] {
        if (current_thread_.empty())
            return nlohmann::json{{"error", "no thread selected"}};
        if (path.empty()) {
            on_attach();   // real dialog (needs a human to pick)
            return nlohmann::json{{"dialog", true}};
        }
        attach_picked_file(path);   // headless: skip the dialog
        return nlohmann::json{{"attaching", path},
                              {"thread", current_thread_}};
    });
}

nlohmann::json HiveWindow::ui_stop() {
    return invoke_on_ui([this] {
        if (current_thread_.empty())
            return nlohmann::json{{"error", "no thread selected"}};
        // Thread-level cancel (the removed title-bar button's path) —
        // kept for the UiApi; human UI cancel is per-agent via the
        // roster context menu (Phase 57).
        std::string tid = current_thread_;
        set_status("Cancelling…");
        run_async([this, async = async_, tid] {
            async->api.cancel_thread(tid);
            std::lock_guard<std::mutex> lk(async->queue_m);
            async->done_queue.push_back([this, async] {
                if (alive_) set_status("Cancelled");
            });
            async->dispatcher.emit();
        });
        return nlohmann::json{{"cancel_requested", true}};
    });
}

nlohmann::json HiveWindow::ui_close() {
    return invoke_on_ui([this] {
        close();
        return nlohmann::json{{"closing", true}};
    });
}

nlohmann::json HiveWindow::ui_delete_thread(const std::string& id) {
    // Confirm dialog is UI chrome; the API path performs the same delete +
    // view cleanup the dialog's OK response does.
    api_.delete_thread(id);
    return invoke_on_ui([this, id] {
        if (current_thread_ == id) {
            current_thread_.clear();
            update_usage_bar();
            last_message_id_.clear();
            rendered_msg_ids_.clear();
            while (auto* ch = messages_box_.get_first_child())
                messages_box_.remove(*ch);
            rendered_.clear();
        }
        refresh_threads();
        return nlohmann::json{{"deleted", true}, {"id", id}};
    });
}

} // namespace hive
