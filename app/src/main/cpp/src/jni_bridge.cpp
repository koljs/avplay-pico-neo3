#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <mutex>

#include "vr_app.h"

#define LOG_TAG "avplayvr"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {
std::mutex g_lock;
ANativeWindow* g_pendingWindow = nullptr;
int g_pendingW = 0, g_pendingH = 0;
jobject g_activityRef = nullptr;
}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeInit(JNIEnv* env, jclass, jobject activity) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_activityRef) env->DeleteGlobalRef(g_activityRef);
    g_activityRef = activity ? env->NewGlobalRef(activity) : nullptr;
    LOGI("nativeInit");
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeSetSurface(JNIEnv* env, jclass, jobject surface, jint w, jint h) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_pendingWindow) {
        ANativeWindow_release(g_pendingWindow);
        g_pendingWindow = nullptr;
    }
    if (surface) {
        g_pendingWindow = ANativeWindow_fromSurface(env, surface);
        g_pendingW = w;
        g_pendingH = h;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeStart(JNIEnv* env, jclass) {
    JavaVM* vm = nullptr;
    env->GetJavaVM(&vm);
    std::lock_guard<std::mutex> lock(g_lock);
    ANativeWindow* win = nullptr;
    if (g_pendingWindow) {
        win = g_pendingWindow;
        ANativeWindow_acquire(win);
    }
    av::appStart(vm, g_activityRef, win, g_pendingW, g_pendingH);
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeStop(JNIEnv*, jclass) {
    av::appStop();
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeOnPause(JNIEnv*, jclass) {}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeOnResume(JNIEnv*, jclass) {}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeSetHeadQuat(JNIEnv*, jclass, jfloat x, jfloat y, jfloat z,
                                                  jfloat w) {
    av::appSetHeadQuat(x, y, z, w);
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeSetScene(JNIEnv* env, jclass, jstring text) {
    av::appSetScene(env, text);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_avplay_vr_NativeBridge_nativeUploadBitmap(JNIEnv* env, jclass, jobject bitmap) {
    return av::appUploadBitmap(env, bitmap);
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeReleaseTexture(JNIEnv* env, jclass, jint id) {
    av::appReleaseTexture(id, env);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_avplay_vr_NativeBridge_nativeStatus(JNIEnv* env, jclass) {
    return env->NewStringUTF(av::appStatusLine());
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeTap(JNIEnv*, jclass) {
    av::appTap();
}

extern "C" JNIEXPORT void JNICALL
Java_com_avplay_vr_NativeBridge_nativeRecenter(JNIEnv*, jclass) {
    av::appRecenter();
}
