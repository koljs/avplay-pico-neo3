#pragma once
#include <jni.h>

#define XR_USE_PLATFORM_ANDROID 1
#define XR_USE_GRAPHICS_API_OPENGL_ES 1

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <functional>
#include <string>
#include <vector>

#include "math3d.h"

namespace av {

struct XrEyeView {
    Mat4 view;
    Mat4 proj;
    int width = 0;
    int height = 0;
};

struct XrControllerState {
    bool valid = false;
    Vec3 pos;
    Quat rot;
    Vec3 aimPos;
    Quat aimRot;
    float trigger = 0.f;
    float squeeze = 0.f;
    float stickX = 0.f;
    float stickY = 0.f;
    bool a = false, b = false, x = false, y = false, menu = false;
};

// Pico Neo 3 OpenXR 后端。runtime 不存在时 init() 返回 false，上层退回内置 SBS 渲染。
class XrBackend {
public:
    bool init(JavaVM* vm, jobject activity, EGLDisplay display, EGLConfig config, EGLContext context);
    void shutdown();

    bool ready() const { return session_ != XR_NULL_HANDLE; }
    const std::string& runtimeName() const { return runtimeName_; }
    const std::string& runtimeVersion() const { return runtimeVersion_; }
    float refreshRate() const { return refreshRate_; }
    const std::string& error() const { return error_; }

    bool pollInput(XrControllerState out[2]);
    Vec3 headPosition() const { return headPos_; }
    Quat headOrientation() const { return headRot_; }

    bool renderFrame(const std::function<void(int eye, const XrEyeView& eyeView)>& renderEye);
    void requestRecenter();

private:
    bool createInstance();
    bool createSession(EGLDisplay display, EGLConfig config, EGLContext context);
    bool createSwapchains();
    bool createActions();
    bool pollEvents();
    void syncActions();

    PFN_xrGetInstanceProcAddr getProc_ = nullptr;

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId systemId_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace localSpace_ = XR_NULL_HANDLE;
    XrSessionState sessionState_ = XR_SESSION_STATE_UNKNOWN;
    bool sessionRunning_ = false;
    bool exitRequested_ = false;

    XrSwapchain swapchains_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::vector<XrSwapchainImageOpenGLESKHR> images_[2];
    std::vector<GLuint> fbos_[2];
    std::vector<GLuint> depths_[2];
    int width_ = 0;
    int height_ = 0;
    int64_t colorFormat_ = 0;
    int viewCount_ = 0;
    XrViewConfigurationView viewConfigs_[2] = {};

    XrActionSet actionSet_ = XR_NULL_HANDLE;
    XrAction aimAction_ = XR_NULL_HANDLE;
    XrAction gripAction_ = XR_NULL_HANDLE;
    XrAction triggerAction_ = XR_NULL_HANDLE;
    XrAction squeezeAction_ = XR_NULL_HANDLE;
    XrAction stickAction_ = XR_NULL_HANDLE;
    XrAction aAction_ = XR_NULL_HANDLE;
    XrAction bAction_ = XR_NULL_HANDLE;
    XrAction menuAction_ = XR_NULL_HANDLE;
    XrSpace aimSpaces_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};

    Vec3 headPos_;
    Quat headRot_;
    std::string runtimeName_ = "none";
    std::string runtimeVersion_;
    std::string error_;
    float refreshRate_ = 72.f;
    XrTime lastTime_ = 0;
    float floorOffsetY_ = 0.f;   // LOCAL_FLOOR 不可用时的眼高补偿
    EGLDisplay eglDisplay_ = EGL_NO_DISPLAY;
    EGLConfig eglConfig_ = nullptr;
    EGLContext eglContext_ = EGL_NO_CONTEXT;
};

}  // namespace av
