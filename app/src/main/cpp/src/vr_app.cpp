#include "vr_app.h"

#include <android/bitmap.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app.h"
#include "gl_scene.h"
#include "xr_backend.h"

#define LOG_TAG "avplayvr"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace av {
namespace {

struct PendingUpload {
    int id = 0;
    jobject bitmap = nullptr;
};

struct TextureEntry {
    GLuint gl = 0;
    bool external = false;
};

// ---- 全局状态 ----
std::mutex g_mutex;
SceneState g_state;
std::string g_pendingScene;
bool g_hasPendingScene = false;
std::map<int, TextureEntry> g_textures;
std::vector<PendingUpload> g_pendingUploads;
int g_nextTextureId = 1;
float g_headQuat[4] = {0, 0, 0, 1};
std::atomic<bool> g_running{false};
std::thread g_thread;
JavaVM* g_vm = nullptr;
jobject g_activity = nullptr;
ANativeWindow* g_window = nullptr;
int g_windowW = 0, g_windowH = 0;

jclass g_bridgeClass = nullptr;
jmethodID g_onEvent = nullptr;
jmethodID g_onVideoSurface = nullptr;

jobject g_surfaceTexture = nullptr;
jmethodID g_updateTexImage = nullptr;
int g_videoTextureId = 0;

std::string g_status = "init";
std::atomic<float> g_fps{0.f};

// 交互边沿
bool g_prevTrigger = false;
bool g_prevA = false;

Renderer g_renderer;
XrBackend g_xr;

void sendEvent(JNIEnv* env, const char* text) {
    if (!env || !g_bridgeClass || !g_onEvent) return;
    jstring js = env->NewStringUTF(text);
    env->CallStaticVoidMethod(g_bridgeClass, g_onEvent, js);
    env->DeleteLocalRef(js);
}

}  // namespace

// ---------------------------------------------------------------------------
// 纹理管理
// ---------------------------------------------------------------------------
void appUploadBitmapImpl(JNIEnv* env, int id, jobject bitmap) {
    AndroidBitmapInfo info{};
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) {
        LOGE("bitmap info failed id=%d", id);
        return;
    }
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS) {
        LOGE("bitmap lock failed id=%d", id);
        return;
    }
    GLuint tex = 0;
    g_mutex.lock();
    auto it = g_textures.find(id);
    if (it != g_textures.end()) tex = it->second.gl;
    if (!tex) {
        glGenTextures(1, &tex);
        g_textures[id] = TextureEntry{tex, false};
    }
    g_mutex.unlock();

    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)info.width, (GLsizei)info.height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);
    AndroidBitmap_unlockPixels(env, bitmap);

    // 释放 Java 侧全局引用
    env->DeleteGlobalRef(bitmap);
    LOGI("texture %d uploaded %ux%u", id, info.width, info.height);
}

int appUploadBitmap(JNIEnv* env, jobject bitmap) {
    if (!bitmap) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    int id = g_nextTextureId++;
    jobject global = env->NewGlobalRef(bitmap);
    g_pendingUploads.push_back({id, global});
    g_textures[id] = TextureEntry{0, false};
    return id;
}

void appReleaseTexture(int id, JNIEnv*) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_textures.find(id);
    if (it == g_textures.end()) return;
    // 真正的 GL 删除留给渲染线程：置 0 后由下一帧清理
    it->second.gl = 0;
}

GLuint texForId(int id) {
    if (id <= 0) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_textures.find(id);
    return it == g_textures.end() ? 0 : it->second.gl;
}

// ---------------------------------------------------------------------------
// 场景文本协议解析
//   mode home|player|browse|settings
//   focus 3
//   screen tex=12 ext=1 aspect=1.777 proj=0 stereo=1 dist=3.2 playing=1
//   item tex=4 label=5 sel=0
//   hud tex=8
//   btn 0 tex=9
// ---------------------------------------------------------------------------
void parseScene(const std::string& text) {
    SceneState s;
    s.items.clear();
    char line[512];
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string l = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;
        if (l.empty()) continue;
        strncpy(line, l.c_str(), sizeof(line) - 1);
        line[sizeof(line) - 1] = 0;
        char k0[64] = {0};
        if (sscanf(line, "%63s", k0) != 1) continue;
        std::string key(k0);
        if (key == "mode") {
            std::string m = l.substr(5);
            if (m == "home") s.mode = 0;
            else if (m == "player") s.mode = 1;
            else if (m == "browse") s.mode = 2;
            else s.mode = 3;
        } else if (key == "focus") {
            s.focus = atoi(line + 6);
        } else if (key == "screen") {
            int tex = 0, ext = 0, proj = 0, stereo = 0, playing = 0;
            float aspect = 1.777f, dist = 3.0f;
            sscanf(line, "screen tex=%d ext=%d aspect=%f proj=%d stereo=%d dist=%f playing=%d",
                   &tex, &ext, &aspect, &proj, &stereo, &dist, &playing);
            s.screenTexId = tex;
            s.screenExternal = ext == 1;
            s.screenAspect = aspect;
            s.projection = proj;
            s.stereo = stereo;
            s.distance = dist;
            s.playing = playing != 0;
        } else if (key == "item") {
            int tex = 0, label = 0, sel = 0, playable = 1;
            sscanf(line, "item tex=%d label=%d sel=%d playable=%d", &tex, &label, &sel, &playable);
            SceneItem it;
            it.posterId = tex;
            it.labelId = label;
            it.selected = sel != 0;
            it.playable = playable != 0;
            s.items.push_back(it);
        } else if (key == "hud") {
            int tex = 0;
            sscanf(line, "hud tex=%d", &tex);
            s.hudId = tex;
        } else if (key == "btn") {
            int idx = -1, tex = 0;
            sscanf(line, "btn %d tex=%d", &idx, &tex);
            if (idx >= 0 && idx < 5) s.buttonIds[idx] = tex;
        } else if (key == "headtrack") {
            s.headTracking = atoi(line + 10) != 0;
        } else if (key == "fade") {
            s.fade = (float)atof(line + 5);
        }
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    int prevFocus = g_state.focus;
    int prevMode = g_state.mode;
    s.focus = s.focus < 0 ? 0 : s.focus;
    s.hoverItem = g_state.hoverItem;
    s.hoverButton = g_state.hoverButton;
    if (prevMode != s.mode || prevFocus != s.focus) {
        // 模式或焦点变化：轻微淡入，减少视觉跳变
        if (prevMode >= 0) s.fade = 0.0001f;
    }
    g_state = s;
}

void appSetScene(JNIEnv* env, jstring sceneText) {
    if (!sceneText) return;
    const char* chars = env->GetStringUTFChars(sceneText, nullptr);
    std::string text(chars);
    env->ReleaseStringUTFChars(sceneText, chars);
    parseScene(text);
}

void appSetHeadQuat(float x, float y, float z, float w) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_headQuat[0] = x;
    g_headQuat[1] = y;
    g_headQuat[2] = z;
    g_headQuat[3] = w;
}

// ---------------------------------------------------------------------------
// 输入 / 命中
// ---------------------------------------------------------------------------
namespace {

AimRay computeFallbackAim(const Vec3& pos, const Quat& rot) {
    Vec3 forward = Mat4::fromQuatPos(rot, {0, 0, 0}).transformPoint({0, 0, -1});
    AimRay r;
    r.valid = true;
    r.origin = pos;
    r.dir = forward.normalized();
    return r;
}

void updateHover(SceneState& s, const AimRay& aim) {
    s.hoverItem = -1;
    s.hoverButton = -1;
    if (!aim.valid) return;
    if (s.mode == 1) return;
    int count = (int)s.items.size();
    auto frames = Renderer::cardFrames(s, count);
    for (int i = 0; i < count; ++i) {
        if (Renderer::rayQuad(aim, frames[i], nullptr, nullptr)) {
            s.hoverItem = i;
            break;
        }
    }
    for (int i = 0; i < 5; ++i) {
        if (s.buttonIds[i] == 0) continue;
        QuadFrame bf = Renderer::buttonFrame(i);
        if (Renderer::rayQuad(aim, bf, nullptr, nullptr)) {
            s.hoverButton = i;
            break;
        }
    }
}

}  // namespace

void appTap() {
    JNIEnv* env = nullptr;
    g_vm->GetEnv((void**)&env, JNI_VERSION_1_6);
    if (!env) return;
    sendEvent(env, "tap");
}

void appRecenter() {
    g_xr.requestRecenter();
    JNIEnv* env = nullptr;
    g_vm->GetEnv((void**)&env, JNI_VERSION_1_6);
    if (env) sendEvent(env, "recenter");
}

const char* appStatusLine() { return g_status.c_str(); }

// ---------------------------------------------------------------------------
// 渲染线程
// ---------------------------------------------------------------------------
namespace {

JNIEnv* threadEnv() {
    if (!g_vm) return nullptr;
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
    }
    return env;
}

void drainUploads(JNIEnv* env) {
    std::vector<PendingUpload> uploads;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        uploads.swap(g_pendingUploads);
    }
    for (auto& u : uploads) {
        appUploadBitmapImpl(env, u.id, u.bitmap);
    }
}

void updateVideoTexture(JNIEnv* env) {
    if (!g_surfaceTexture || !g_updateTexImage) return;
    env->CallVoidMethod(g_surfaceTexture, g_updateTexImage);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

bool ensureVideoSurface(JNIEnv* env) {
    if (g_surfaceTexture) return true;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    jclass stClass = env->FindClass("android/graphics/SurfaceTexture");
    if (!stClass) return false;
    jmethodID ctor = env->GetMethodID(stClass, "<init>", "(I)V");
    if (!ctor) return false;
    jobject st = env->NewObject(stClass, ctor, (jint)tex);
    if (!st) return false;
    g_surfaceTexture = env->NewGlobalRef(st);
    g_videoTextureId = (int)tex;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_textures[900000] = TextureEntry{tex, true};
    }
    env->CallStaticVoidMethod(g_bridgeClass, g_onVideoSurface, st);
    env->DeleteLocalRef(st);
    LOGI("video SurfaceTexture created, tex=%u", tex);
    return true;
}

void handleInput(JNIEnv* env, SceneState& s, const AimRay& aim, bool trigger) {
    if (trigger && !g_prevTrigger) {
        if (s.hoverItem >= 0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "select:%d", s.hoverItem);
            sendEvent(env, buf);
        } else if (s.hoverButton >= 0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "button:%d", s.hoverButton);
            sendEvent(env, buf);
        } else if (s.mode == 1) {
            sendEvent(env, "toggle");
        }
    }
    g_prevTrigger = trigger;
    (void)aim;
}

void renderLoop() {
    LOGI("render loop start");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) {
        LOGE("EGL init failed");
        return;
    }
    const EGLint cfgAttr[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_NONE};
    EGLConfig config = nullptr;
    EGLint numConfig = 0;
    eglChooseConfig(display, cfgAttr, &config, 1, &numConfig);
    if (!config) {
        LOGE("no EGL config");
        return;
    }
    const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, ctxAttr);
    if (context == EGL_NO_CONTEXT) {
        LOGE("no EGL context");
        return;
    }

    EGLSurface surface = EGL_NO_SURFACE;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_window) surface = eglCreateWindowSurface(display, config, g_window, nullptr);
    }
    if (surface != EGL_NO_SURFACE) {
        eglMakeCurrent(display, surface, surface, context);
        EGLint w = 0, h = 0;
        eglQuerySurface(display, surface, EGL_WIDTH, &w);
        eglQuerySurface(display, surface, EGL_HEIGHT, &h);
        g_windowW = w;
        g_windowH = h;
        LOGI("window surface %dx%d", w, h);
    } else {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
        LOGI("no window surface (XR mode)");
    }
    LOGI("GL: %s / %s", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    if (!g_renderer.init()) {
        LOGE("renderer init failed");
        g_status = "renderer init failed";
    }

    JNIEnv* env = threadEnv();

    // 尝试 OpenXR；Pico Neo 3 上命中 runtime 即走原生 VR 通路
    bool xrOk = false;
    if (env && g_activity) {
        xrOk = g_xr.init(g_vm, g_activity, display, config, context);
        if (xrOk) {
            g_status = "OpenXR: " + g_xr.runtimeName() + " " + g_xr.runtimeVersion();
        } else {
            g_status = "Fallback (" + g_xr.error() + ")";
        }
        LOGI("XR=%d status=%s", (int)xrOk, g_status.c_str());
    }

    auto lastFrame = std::chrono::steady_clock::now();
    int frameCounter = 0;

    while (g_running.load()) {
        if (!xrOk) {
            if (surface == EGL_NO_SURFACE) break;
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_state.fade < 1.f) {
                g_state.fade = std::min(1.f, g_state.fade + 0.06f);
            }
        }
        if (env) {
            drainUploads(env);
            updateVideoTexture(env);
        }

        // 视频纹理：必须在锁外创建（JNI 回调会回到 Java/Kotlin，避免自锁）
        bool wantVideo = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            wantVideo = (g_state.mode == 1 && g_state.screenExternal);
        }
        if (wantVideo && !g_surfaceTexture && env) ensureVideoSurface(env);
        if (wantVideo && g_surfaceTexture) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_state.screenTexId = 900000;
        }

        if (xrOk) {
            bool frameOk = g_xr.renderFrame([&](int eye, const XrEyeView& ev) {
                SceneState snap;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    snap = g_state;
                }
                AimRay aim;
                if (eye == 0) {
                    XrControllerState ctrl[2];
                    g_xr.pollInput(ctrl);
                    // 优先右手，其次左手；手柄都不可用时用头部射线，保证任何姿势都能操作
                    int hand = ctrl[1].valid ? 1 : (ctrl[0].valid ? 0 : -1);
                    if (hand >= 0) {
                        aim.valid = true;
                        aim.origin = ctrl[hand].aimPos;
                        Vec3 fwd = Mat4::fromQuatPos(ctrl[hand].aimRot, {0, 0, 0})
                                       .transformPoint({0, 0, -1});
                        aim.dir = fwd.normalized();
                    } else {
                        // 头射线兜底：原地不动时指向正前方
                        aim.valid = true;
                        aim.origin = g_xr.headPosition();
                        Vec3 fwd = Mat4::fromQuatPos(g_xr.headOrientation(), {0, 0, 0})
                                       .transformPoint({0, 0, -1});
                        aim.dir = fwd.normalized();
                    }
                    updateHover(snap, aim);
                    {
                        std::lock_guard<std::mutex> lock(g_mutex);
                        g_state.hoverItem = snap.hoverItem;
                        g_state.hoverButton = snap.hoverButton;
                    }
                    if (env) handleInput(env, snap, aim, hand >= 0 && ctrl[hand].trigger > 0.6f);
                    // 限流诊断：每 ~2 秒打一行输入状态，便于现场判断手柄是否在线
                    static auto lastCtrlLog = std::chrono::steady_clock::now();
                    auto nowTs = std::chrono::steady_clock::now();
                    if (std::chrono::duration<float>(nowTs - lastCtrlLog).count() > 5.0f) {
                        lastCtrlLog = nowTs;
                        LOGI("input: hand=%d L(valid=%d) R(valid=%d trig=%.2f) "
                             "hover=%d/%d head=(%.2f,%.2f,%.2f)",
                             hand, (int)ctrl[0].valid, (int)ctrl[1].valid, ctrl[1].trigger,
                             snap.hoverItem, snap.hoverButton,
                             g_xr.headPosition().x, g_xr.headPosition().y, g_xr.headPosition().z);
                    }
                }
                g_renderer.draw(snap, ev.view, ev.proj, g_xr.headPosition(), eye, ev.width, ev.height,
                                aim, nullptr);
            });
            if (!frameOk) {
                LOGI("XR frame loop ended");
                xrOk = false;
                break;
            }
        } else {
            SceneState snap;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                snap = g_state;
            }
            Quat q = snap.headTracking
                         ? Quat(g_headQuat[0], g_headQuat[1], g_headQuat[2], g_headQuat[3]).normalized()
                         : Quat(0, 0, 0, 1);
            Vec3 headPos(0.f, 1.6f, 0.f);
            // 由四元数生成视图矩阵：相机朝向 -Z
            Mat4 camera = Mat4::fromQuatPos(q, headPos);
            Mat4 view = camera.inverse();
            float aspect = g_windowH > 0 ? (float)g_windowW / (float)g_windowH : 1.77f;
            Mat4 proj = Mat4::perspective(1.4f, aspect, 0.05f, 100.f);
            AimRay aim = computeFallbackAim(headPos + Vec3(0, 0, 0), q);
            updateHover(snap, aim);
            g_renderer.draw(snap, view, proj, headPos, 0, g_windowW, g_windowH, aim, nullptr);
            if (surface != EGL_NO_SURFACE) eglSwapBuffers(display, surface);
        }

        frameCounter++;
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - lastFrame).count();
        if (dt >= 0.5f) {
            g_fps.store(frameCounter / dt);
            frameCounter = 0;
            lastFrame = now;
        }
    }

    g_xr.shutdown();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    eglDestroyContext(display, context);
    eglTerminate(display);
    LOGI("render loop exit");
}

}  // namespace

void appStart(JavaVM* vm, jobject activity, ANativeWindow* window, int width, int height) {
    if (g_running.exchange(true)) return;
    g_vm = vm;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_window = window;
        g_windowW = width;
        g_windowH = height;
        if (g_activity) {
            JNIEnv* env = nullptr;
            vm->GetEnv((void**)&env, JNI_VERSION_1_6);
            if (env) env->DeleteGlobalRef(g_activity);
        }
        JNIEnv* env = nullptr;
        vm->GetEnv((void**)&env, JNI_VERSION_1_6);
        g_activity = env ? env->NewGlobalRef(activity) : nullptr;
        if (env && !g_bridgeClass) {
            jclass c = env->FindClass("com/avplay/vr/NativeBridge");
            if (c) {
                g_bridgeClass = (jclass)env->NewGlobalRef(c);
                g_onEvent = env->GetStaticMethodID(g_bridgeClass, "onEvent", "(Ljava/lang/String;)V");
                g_onVideoSurface = env->GetStaticMethodID(g_bridgeClass, "onVideoSurface",
                                                          "(Landroid/graphics/SurfaceTexture;)V");
                jclass stc = env->FindClass("android/graphics/SurfaceTexture");
                if (stc) g_updateTexImage = env->GetMethodID(stc, "updateTexImage", "()V");
            }
        }
    }
    g_thread = std::thread(renderLoop);
}

void appStop() {
    if (!g_running.exchange(false)) return;
    if (g_thread.joinable()) g_thread.join();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_window) {
        ANativeWindow_release(g_window);
        g_window = nullptr;
    }
}

}  // namespace av
