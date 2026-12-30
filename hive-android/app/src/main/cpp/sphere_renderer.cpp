// ============================================================================
// Android surface adapter for the shared voice renderer.
// ============================================================================
#include <jni.h>
#include <android/log.h>
#include <GLES2/gl2.h>
#define HIVE_VOICE_ES
#include <hivemind/VoiceHalo.h>

namespace {
// Each GLSurfaceView has its own rendering thread and EGL context.
thread_local hive::voice::Halo halo;
thread_local int width = 0, height = 0;
}

extern "C" {
JNIEXPORT void JNICALL
Java_com_hivemind_voice_SphereNative_nativeInit(JNIEnv*, jobject) {
    // A new context owns fresh object names. The old ones died with EGL.
    halo = {};
    std::string error;
    if (!halo.init(error))
        __android_log_print(ANDROID_LOG_ERROR, "HiveVoice", "Halo init failed %s", error.c_str());
}

JNIEXPORT void JNICALL
Java_com_hivemind_voice_SphereNative_nativeResize(JNIEnv*, jobject, jint w, jint h) {
    width = w;
    height = h;
}

JNIEXPORT void JNICALL
Java_com_hivemind_voice_SphereNative_nativeRender(JNIEnv*, jobject, jfloat dt, jfloat level, jint state) {
    halo.draw(width, height, dt, level, state);
}
}
