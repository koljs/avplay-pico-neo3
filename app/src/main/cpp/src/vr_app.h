#pragma once
#include <jni.h>

#include <android/native_window.h>

namespace av {

// 应用主入口：由 jni_bridge 调用。内部管理 EGL / OpenXR / 渲染线程。
void appStart(JavaVM* vm, jobject activity, ANativeWindow* window, int width, int height);
void appStop();
void appSetHeadQuat(float x, float y, float z, float w);
void appSetScene(JNIEnv* env, jstring sceneText);
int appUploadBitmap(JNIEnv* env, jobject bitmap);
void appReleaseTexture(int id, JNIEnv* env);
void appTap();                 // 无控制器时的点击（触摸/按键）
void appRecenter();
void appSetVideoState(JNIEnv* env, jboolean playing, jfloat positionMs, jfloat durationMs);
const char* appStatusLine();   // 供 HUD / 诊断使用

}  // namespace av
