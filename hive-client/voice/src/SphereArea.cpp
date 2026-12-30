#include "SphereArea.h"
#include <gdkmm/frameclock.h>

#include <epoxy/gl.h>

#include <hivemind/VoiceHalo.h>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace hv {

std::string SphereArea::glInfo_;

SphereArea::SphereArea() {
    set_required_version(3, 3);
    set_auto_render(false);
    probeEnabled_ = std::getenv("HIVE_VOICE_GL_PROBE") != nullptr;
}

SphereArea::SphereArea(BaseObjectType* cobject,
                       const Glib::RefPtr<Gtk::Builder>&)
    : Gtk::GLArea(cobject) {
    set_required_version(3, 3);
    set_auto_render(false);
    probeEnabled_ = std::getenv("HIVE_VOICE_GL_PROBE") != nullptr;
}

SphereArea::~SphereArea() {
    if (tickId_ != 0) remove_tick_callback(tickId_);
}

void SphereArea::setLevel(float level) {
    targetLevel_ = std::clamp(level, 0.0f, 1.0f);
}

void SphereArea::setState(SphereState state) {
    if (state_ == state) return;
    state_ = state;
    nextFrame_ = 0;
}

void SphereArea::on_realize() {
    Gtk::GLArea::on_realize();
    nextFrame_ = lastRender_ = 0;
    initFailed_ = false;
    tickId_ = add_tick_callback(sigc::mem_fun(*this, &SphereArea::tick));
}

void SphereArea::on_unrealize() {
    if (tickId_ != 0) {
        remove_tick_callback(tickId_);
        tickId_ = 0;
    }
    if (renderer_) {
        make_current();
        if (!has_error()) {
            renderer_->destroy();
            glDeleteVertexArrays(1, &vao_);
        }
        vao_ = 0;
        renderer_.reset();
    }
    Gtk::GLArea::on_unrealize();
}

void SphereArea::on_resize(int width, int height) {
    Gtk::GLArea::on_resize(width, height);
    viewportW_ = width;
    viewportH_ = height;
    queue_render();
}

bool SphereArea::initGL() {
    make_current();
    if (glInfo_.empty()) {
        const auto* rend = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        const auto* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        const auto* vend = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
        glInfo_ = std::string(vend ? vend : "?") + " | " +
                  (rend ? rend : "?") + " | " + (ver ? ver : "?");
        fprintf(stderr, "hive-voice: GL: %s\n", glInfo_.c_str());
    }
    auto renderer = std::make_unique<hive::voice::Halo>();
    std::string error;
    if (!renderer->init(error)) {
        std::fprintf(stderr, "hive-voice: halo initialization failed %s\n", error.c_str());
        return false;
    }
    renderer_ = std::move(renderer);
    glGenVertexArrays(1, &vao_);
    return true;
}

bool SphereArea::tick(const Glib::RefPtr<Gdk::FrameClock>& clock) {
    if (!get_mapped() || initFailed_) return true;
    const auto now = clock->get_frame_time();
    if (now + 500 >= nextFrame_ || shotPending()) {
        const int fps = state_ == SphereState::Idle ? 20 :
            (state_ == SphereState::Listening || state_ == SphereState::Speaking) ? 60 : 30;
        const auto period = 1000000 / fps;
        if (now - nextFrame_ >= period) nextFrame_ = now;
        nextFrame_ += period;
        queue_render();
    }
    return true;
}

bool SphereArea::on_render(const Glib::RefPtr<Gdk::GLContext>&) {
    if (initFailed_) return false;
    if (!renderer_ && !initGL()) {
        initFailed_ = true;
        return false;
    }
    const auto now = g_get_monotonic_time();
    const float dt = lastRender_ ? static_cast<float>(now - lastRender_) / 1000000.f : 0.f;
    lastRender_ = now;
    glEnable(GL_PROGRAM_POINT_SIZE);
    glBindVertexArray(vao_);
    renderer_->draw(viewportW_, viewportH_, dt, targetLevel_, static_cast<int>(state_));
    glBindVertexArray(0);
    glDisable(GL_PROGRAM_POINT_SIZE);

    // Queued readback screenshot — runs inside on_render while the GLArea
    // framebuffer is still bound.
    if (!pendingShot_.empty()) {
        const int w = static_cast<int>(viewportW_),
                  h = static_cast<int>(viewportH_);
        if (w > 0 && h > 0) {
            std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            // glReadPixels is bottom-up — flip rows for the texture.
            std::vector<unsigned char> flip(px.size());
            const size_t stride = static_cast<size_t>(w) * 4;
            for (int y = 0; y < h; ++y)
                std::memcpy(flip.data() + static_cast<size_t>(y) * stride,
                            px.data() + static_cast<size_t>(h - 1 - y) * stride,
                            stride);
            GBytes* bytes = g_bytes_new(flip.data(), flip.size());
            GdkTexture* tex = gdk_memory_texture_new(
                w, h, GDK_MEMORY_R8G8B8A8, bytes, stride);
            gdk_texture_save_to_png(tex, pendingShot_.c_str());
            g_object_unref(tex);
            g_bytes_unref(bytes);
        }
        pendingShot_.clear();
    }

    // Periodic readback probe: the definitive answer to "did the GPU
    // draw anything?" when the display path (HDR/compositor) is suspect.
    if (probeEnabled_ && (renderCount_ % 60) == 0) {
        const int w = static_cast<int>(viewportW_),
                  h = static_cast<int>(viewportH_);
        if (w > 0 && h > 0) {
            std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            float best = 0.0f;
            for (size_t i = 0; i + 2 < px.size(); i += 4) {
                const float l = 0.2126f * px[i] + 0.7152f * px[i + 1] +
                                0.0722f * px[i + 2];
                if (l > best) best = l;
            }
            maxLum_ = best;
        }
        lastGlError_ = glGetError();
    }
    ++renderCount_;

    return true;
}

std::string SphereArea::debugStats() const {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "renders=%u viewport=%.0fx%.0f max_lum=%.1f/255 "
                  "gl_error=0x%x programs=%u/%u vao=%u level=%.2f state=%.2f",
                  renderCount_, static_cast<double>(viewportW_),
                  static_cast<double>(viewportH_), static_cast<double>(maxLum_),
                  lastGlError_, renderer_ ? renderer_->swarmId() : 0,
                  renderer_ ? renderer_->fieldId() : 0, vao_,
                  renderer_ ? renderer_->level() : 0.0, static_cast<double>(state_));
    return buf;
}

}  // namespace hv
