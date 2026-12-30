#pragma once

#include <gtkmm/glarea.h>
#include <gtkmm/builder.h>

#include <memory>
#include <cstdint>
#include <string>

namespace hive::voice { class Halo; }

namespace hv {

// Visual states — shared with Android SphereView and VoiceHalo.h.
enum class SphereState { Idle = 0, Listening, Thinking, Speaking, Processing };

/// GTK host for the shared, audio-reactive HiveMind voice animation.
class SphereArea : public Gtk::GLArea {
 public:
    SphereArea();
    SphereArea(BaseObjectType* cobject, const Glib::RefPtr<Gtk::Builder>&);
    ~SphereArea() override;

    void setLevel(float level);        // 0..1 instantaneous target
    void setState(SphereState state);  // eased toward in the render loop

    // GL renderer/version captured at initGL ("" until first render) —
    // surfaced through diagnostic hooks for headless diagnosis.
    static std::string glInfo() { return glInfo_; }

    // Headless render diagnosis: frame count + periodic
    // framebuffer readback proving whether the GPU drew anything.
    // Probe runs only when HIVE_VOICE_GL_PROBE is set.
    std::string debugStats() const;

    // Queue a framebuffer-readback screenshot (saved on the next render —
    // the GLArea framebuffer is only bound during on_render). This is the
    // screenshot path that SEES GL content; GtkWidgetPaintable snapshots
    // render GLAreas black.
    void queueShot(const std::string& path) { pendingShot_ = path; }
    bool shotPending() const { return !pendingShot_.empty(); }

 private:
    static std::string glInfo_;
    unsigned int renderCount_ = 0;
    float maxLum_ = -1.0f;
    unsigned int lastGlError_ = 0;
    bool probeEnabled_ = false;
    std::string pendingShot_;

 protected:
    void on_realize() override;
    void on_unrealize() override;
    bool on_render(const Glib::RefPtr<Gdk::GLContext>& context) override;
    void on_resize(int width, int height) override;

 private:
    bool tick(const Glib::RefPtr<Gdk::FrameClock>& clock);
    bool initGL();
    std::unique_ptr<hive::voice::Halo> renderer_;
    unsigned int vao_ = 0;
    int viewportW_ = 0, viewportH_ = 0;
    bool initFailed_ = false;
    float targetLevel_ = 0.0f;
    SphereState state_ = SphereState::Idle;
    std::int64_t nextFrame_ = 0, lastRender_ = 0;
    unsigned int tickId_ = 0;
};

}  // namespace hv
