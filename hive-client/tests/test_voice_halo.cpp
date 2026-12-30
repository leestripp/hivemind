// ============================================================================
// Headless rendering and timing checks for the shared voice animation.
// ============================================================================
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#define HIVE_VOICE_ES
#include <hivemind/VoiceHalo.h>

#include <cassert>
#include <cstdio>
#include <limits>

using hive::voice::Halo;
using hive::voice::Motion;

static void check_motion() {
    Motion syllable;
    syllable.advance(.05f, .9f, 3);
    assert(syllable.level > .8f);
    syllable.advance(.10f, 0.f, 3);
    assert(syllable.level < .21f && syllable.history[3] > .8f);

    Motion fast, slow;
    for (int i = 0; i < 60; ++i) fast.advance(1.f / 60, .36f, 3);
    for (int i = 0; i < 20; ++i) slow.advance(1.f / 20, .36f, 3);
    assert(std::abs(fast.level - slow.level) < .001f);
    assert(std::abs(fast.weights[2] - slow.weights[2]) < .001f);
    assert(fast.history[28] > .1f && fast.history[35] == 0);
    for (int i = 0; i < 40; ++i) {
        fast.advance(.05f, 1.f, 0);
        assert(fast.weights[0] == 0 && fast.weights[1] == 0);
    }
    assert(fast.history.back() < .05f);
    fast.advance(.05f, std::numeric_limits<float>::quiet_NaN(), 1);
    assert(fast.level < .01f);
}

int main() {
    check_motion();
    const auto display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display, nullptr, nullptr)) return 77;
    const EGLint options[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count;
    if (!eglChooseConfig(display, options, &config, 1, &count) || !count) return 77;
    constexpr int w = 192, h = 320;
    const EGLint size[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    auto surface = eglCreatePbufferSurface(display, config, size);
    auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    assert(eglMakeCurrent(display, surface, surface, context));
    Halo halo;
    std::string error;
    std::vector<unsigned char> pixels(w*h*4), first;
    for (int pass = 0; pass < 2; ++pass) {
        if (!halo.init(error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        for (int state : {0, 1, 4, 2, 3}) {
            for (int i = 0; i < 10; ++i) halo.draw(w, h, .08f, .49f, state);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            assert(glGetError() == GL_NO_ERROR);
            int bright = 0;
            for (size_t i = 0; i < pixels.size(); i += 4)
                if (std::max({pixels[i], pixels[i+1], pixels[i+2]}) > 140) ++bright;
            assert(bright > 80 && bright < w*h/3);
            if (state == 0) {
                if (pass == 0) first = pixels;
                else assert(pixels == first);
            }
            if (state == 1 || state == 3) assert(halo.level() > .65f);
            else assert(halo.level() < .02f);
        }
        halo.destroy();
        assert(glGetError() == GL_NO_ERROR);
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    eglTerminate(display);
}
