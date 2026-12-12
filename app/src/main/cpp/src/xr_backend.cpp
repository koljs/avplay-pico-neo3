#include "xr_backend.h"

#include <android/log.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cmath>
#include <cstring>
#include <vector>

#define LOG_TAG "avplayvr"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace av {
namespace {

Mat4 projectionFromFov(const XrFovf& fov, float nearZ, float farZ) {
    float tanL = std::tan(fov.angleLeft);
    float tanR = std::tan(fov.angleRight);
    float tanU = std::tan(fov.angleUp);
    float tanD = std::tan(fov.angleDown);
    Mat4 m;
    std::memset(m.m, 0, sizeof(m.m));
    m.m[0] = 2.f / (tanR - tanL);
    m.m[5] = 2.f / (tanU - tanD);
    m.m[8] = (tanR + tanL) / (tanR - tanL);
    m.m[9] = (tanU + tanD) / (tanU - tanD);
    m.m[10] = -(farZ + nearZ) / (farZ - nearZ);
    m.m[11] = -1.f;
    m.m[14] = -(2.f * farZ * nearZ) / (farZ - nearZ);
    return m;
}

Quat toQuat(const XrQuaternionf& q) { return Quat{q.x, q.y, q.z, q.w}.normalized(); }
Vec3 toVec(const XrVector3f& v) { return Vec3{v.x, v.y, v.z}; }

}  // namespace

bool XrBackend::init(JavaVM* vm, jobject activity, EGLDisplay display, EGLConfig config,
                     EGLContext context) {
    eglDisplay_ = display;
    eglConfig_ = config;
    eglContext_ = context;

    // ---- loader 初始化（Android 必须，XR_KHR_loader_init_android）----
    PFN_xrInitializeLoaderKHR initializeLoader = nullptr;
    XrResult r = xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                       (PFN_xrVoidFunction*)&initializeLoader);
    if (XR_FAILED(r) || !initializeLoader) {
        error_ = "loader_init_unavailable";
        LOGE("xrInitializeLoaderKHR unavailable (%d)", r);
        return false;
    }
    XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loaderInfo.applicationVM = vm;
    loaderInfo.applicationContext = activity;
    r = initializeLoader((XrLoaderInitInfoBaseHeaderKHR*)&loaderInfo);
    if (XR_FAILED(r)) {
        error_ = "loader_init_failed";
        LOGE("xrInitializeLoaderKHR failed (%d)", r);
        return false;
    }

    // ---- 实例扩展可用性 ----
    uint32_t extCount = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr);
    std::vector<XrExtensionProperties> props(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, props.data());
    bool hasAndroid = false, hasGles = false, hasBdController = false;
    for (auto& p : props) {
        if (strcmp(p.extensionName, XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME) == 0) hasAndroid = true;
        if (strcmp(p.extensionName, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME) == 0) hasGles = true;
        // Pico 的 pico_neo3_controller / pico4_controller 交互配置只有启用该扩展才被 runtime 接受，
        // 否则 xrSuggestInteractionProfileBindings 返回 XR_ERROR_PATH_UNSUPPORTED(-22)。
        if (strcmp(p.extensionName, "XR_BD_controller_interaction") == 0) hasBdController = true;
        LOGI("xr ext: %s", p.extensionName);
    }
    if (!hasAndroid || !hasGles) {
        error_ = "missing_required_extensions";
        LOGE("XR runtime missing android/gles extension");
        return false;
    }

    const char* enabled[3];
    uint32_t enabledCount = 0;
    enabled[enabledCount++] = XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME;
    enabled[enabledCount++] = XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME;
    if (hasBdController) enabled[enabledCount++] = "XR_BD_controller_interaction";
    LOGI("enabling %u instance extensions (bd_controller=%d)", enabledCount, (int)hasBdController);

    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = vm;
    androidInfo.applicationActivity = activity;
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    createInfo.next = &androidInfo;
    strncpy(createInfo.applicationInfo.applicationName, "AvPlayVR", XR_MAX_APPLICATION_NAME_SIZE);
    createInfo.applicationInfo.applicationVersion = 1;
    strncpy(createInfo.applicationInfo.engineName, "avplayvr-native", XR_MAX_ENGINE_NAME_SIZE);
    createInfo.applicationInfo.engineVersion = 1;
    createInfo.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    createInfo.enabledExtensionCount = enabledCount;
    createInfo.enabledExtensionNames = enabled;

    r = xrCreateInstance(&createInfo, &instance_);
    if (XR_FAILED(r)) {
        error_ = "instance_create_failed";
        LOGE("xrCreateInstance failed (%d)", r);
        return false;
    }

    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(instance_, &ip))) {
        runtimeName_ = ip.runtimeName;
        char buf[64];
        snprintf(buf, sizeof(buf), "%u.%u.%u", XR_VERSION_MAJOR(ip.runtimeVersion),
                 XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));
        runtimeVersion_ = buf;
        LOGI("XR runtime: %s %s", runtimeName_.c_str(), runtimeVersion_.c_str());
    }

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xrGetSystem(instance_, &systemInfo, &systemId_);
    if (XR_FAILED(r)) {
        error_ = "no_hmd_system";
        LOGE("xrGetSystem failed (%d)", r);
        return false;
    }

    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_SUCCEEDED(xrGetSystemProperties(instance_, systemId_, &sp))) {
        LOGI("XR system: %s vendor=%u", sp.systemName, sp.vendorId);
    }

    // OpenXR 规范：capacityInput 与 countOutput 的关系必须成对使用。
    // 探测调用必须 capacityInput=0 + views=NULL，否则 Pico XRT runtime 会按
    // capacityInput 写数组，直接踩空指针（xrEnumerateViewConfigurationViews 内 SIGSEGV）。
    uint32_t vc = 0;
    r = xrEnumerateViewConfigurationViews(instance_, systemId_,
                                          XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &vc,
                                          nullptr);
    if (XR_FAILED(r) || vc == 0 || vc > 2) {
        error_ = "view_config_enum_failed";
        LOGE("xrEnumerateViewConfigurationViews(count) failed r=%d count=%u", r, vc);
        return false;
    }
    for (uint32_t i = 0; i < vc; ++i) viewConfigs_[i] = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
    r = xrEnumerateViewConfigurationViews(instance_, systemId_,
                                          XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, vc, &vc,
                                          viewConfigs_);
    if (XR_FAILED(r)) {
        error_ = "view_config_fill_failed";
        LOGE("xrEnumerateViewConfigurationViews(fill) failed r=%d", r);
        return false;
    }
    viewCount_ = (int)vc;
    LOGI("view configs: %u  %ux%u / %ux%u", vc,
         viewConfigs_[0].recommendedImageRectWidth, viewConfigs_[0].recommendedImageRectHeight,
         vc > 1 ? viewConfigs_[1].recommendedImageRectWidth : 0,
         vc > 1 ? viewConfigs_[1].recommendedImageRectHeight : 0);
    if (viewCount_ < 2) {
        // 部分设备只报 1，按双目处理
        viewConfigs_[1] = viewConfigs_[0];
        viewCount_ = 2;
    }

    if (!createSession(display, config, context)) return false;
    if (!createSwapchains()) return false;
    if (!createActions()) return false;
    return true;
}

bool XrBackend::createSession(EGLDisplay display, EGLConfig config, EGLContext context) {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReqs = nullptr;
    xrGetInstanceProcAddr(instance_, "xrGetOpenGLESGraphicsRequirementsKHR",
                          (PFN_xrVoidFunction*)&getReqs);
    if (getReqs) {
        XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
        if (XR_SUCCEEDED(getReqs(instance_, systemId_, &reqs))) {
            LOGI("GLES requirements: %u.%u .. %u.%u", XR_VERSION_MAJOR(reqs.minApiVersionSupported),
                 XR_VERSION_MINOR(reqs.minApiVersionSupported),
                 XR_VERSION_MAJOR(reqs.maxApiVersionSupported),
                 XR_VERSION_MINOR(reqs.maxApiVersionSupported));
        }
    }

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = display;
    binding.config = config;
    binding.context = context;

    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = systemId_;
    XrResult r = xrCreateSession(instance_, &sci, &session_);
    if (XR_FAILED(r)) {
        error_ = "session_create_failed";
        LOGE("xrCreateSession failed (%d)", r);
        return false;
    }

    // 场景按「地面原点」布局（地面 y=0、卡片 y=1.55、工具栏 y=0.80），
    // 因此必须用 LOCAL_FLOOR：LOCAL 的原点在头部初始位置，会让手柄 y≈-0.5，
    // 射线从腰部以下发出，永远够不到货架。
    XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR;
    rsci.poseInReferenceSpace.orientation = {0, 0, 0, 1};
    rsci.poseInReferenceSpace.position = {0, 0, 0};
    r = xrCreateReferenceSpace(session_, &rsci, &localSpace_);
    if (XR_FAILED(r)) {
        // 部分 runtime 不支持 LOCAL_FLOOR，退回 LOCAL 并把整个场景下移一个眼高
        LOGW("LOCAL_FLOOR unsupported (%d), falling back to LOCAL with +1.6m offset", r);
        rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        r = xrCreateReferenceSpace(session_, &rsci, &localSpace_);
        floorOffsetY_ = 1.6f;
    } else {
        LOGI("reference space: LOCAL_FLOOR");
    }
    if (XR_FAILED(r)) {
        error_ = "space_create_failed";
        return false;
    }
    return true;
}

bool XrBackend::createSwapchains() {
    uint32_t fmtCount = 0;
    xrEnumerateSwapchainFormats(session_, 0, &fmtCount, nullptr);
    std::vector<int64_t> formats(fmtCount);
    xrEnumerateSwapchainFormats(session_, fmtCount, &fmtCount, formats.data());
    int64_t chosen = formats.empty() ? GL_RGBA8 : formats[0];
    for (int64_t f : formats) {
        if (f == GL_SRGB8_ALPHA8) { chosen = f; break; }
        if (f == GL_RGBA8) chosen = f;
    }
    colorFormat_ = chosen;
    LOGI("swapchain format = 0x%llx (%u formats)", (long long)chosen, fmtCount);

    for (int eye = 0; eye < 2; ++eye) {
        width_ = (int)viewConfigs_[eye].recommendedImageRectWidth;
        height_ = (int)viewConfigs_[eye].recommendedImageRectHeight;
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = colorFormat_;
        sci.sampleCount = 1;
        sci.width = width_;
        sci.height = height_;
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        if (XR_FAILED(xrCreateSwapchain(session_, &sci, &swapchains_[eye]))) {
            error_ = "swapchain_create_failed";
            return false;
        }
        uint32_t imageCount = 0;
        xrEnumerateSwapchainImages(swapchains_[eye], 0, &imageCount, nullptr);
        images_[eye].assign(imageCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        xrEnumerateSwapchainImages(swapchains_[eye], imageCount, &imageCount,
                                   (XrSwapchainImageBaseHeader*)images_[eye].data());
        fbos_[eye].assign(imageCount, 0);
        depths_[eye].assign(imageCount, 0);
        for (uint32_t i = 0; i < imageCount; ++i) {
            glGenFramebuffers(1, &fbos_[eye][i]);
            glBindFramebuffer(GL_FRAMEBUFFER, fbos_[eye][i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   images_[eye][i].image, 0);
            glGenRenderbuffers(1, &depths_[eye][i]);
            glBindRenderbuffer(GL_RENDERBUFFER, depths_[eye][i]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width_, height_);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                      depths_[eye][i]);
            GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            if (status != GL_FRAMEBUFFER_COMPLETE) LOGE("XR FBO incomplete 0x%x", status);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    return true;
}

bool XrBackend::createActions() {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(asci.actionSetName, "gameplay");
    strcpy(asci.localizedActionSetName, "Gameplay");
    asci.priority = 0;
    if (XR_FAILED(xrCreateActionSet(instance_, &asci, &actionSet_))) {
        error_ = "action_set_failed";
        return false;
    }

    auto createAction = [&](const char* name, const char* localized, XrActionType type) {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(aci.actionName, name);
        strcpy(aci.localizedActionName, localized);
        aci.actionType = type;
        aci.countSubactionPaths = 2;
        XrPath paths[2] = {XR_NULL_PATH, XR_NULL_PATH};
        xrStringToPath(instance_, "/user/hand/left", &paths[0]);
        xrStringToPath(instance_, "/user/hand/right", &paths[1]);
        aci.subactionPaths = paths;
        XrAction action = XR_NULL_HANDLE;
        xrCreateAction(actionSet_, &aci, &action);
        return action;
    };

    aimAction_ = createAction("aim_pose", "Aim Pose", XR_ACTION_TYPE_POSE_INPUT);
    gripAction_ = createAction("grip_pose", "Grip Pose", XR_ACTION_TYPE_POSE_INPUT);
    triggerAction_ = createAction("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT);
    squeezeAction_ = createAction("squeeze", "Squeeze", XR_ACTION_TYPE_FLOAT_INPUT);
    stickAction_ = createAction("thumbstick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT);
    aAction_ = createAction("button_a", "A", XR_ACTION_TYPE_BOOLEAN_INPUT);
    bAction_ = createAction("button_b", "B", XR_ACTION_TYPE_BOOLEAN_INPUT);
    menuAction_ = createAction("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT);

    if (!aimAction_ || !triggerAction_) {
        error_ = "action_create_failed";
        return false;
    }

    // Pico Neo 3 / Pico 4 交互配置 + 通用兜底。
    // Pico XRT runtime 对整批 binding 是原子的：任一 component 路径不被该 profile 接受，
    // 整批返回 XR_ERROR_PATH_UNSUPPORTED(-22)。所以先整批提交，失败则逐项探测，
    // 把可用绑定挑出来再提交一次，避免一个错误路径废掉所有手柄输入。
    struct ProfileBinding {
        const char* profile;
        const char* aim;
        const char* trigger;
        const char* squeeze;
        const char* stick;
        const char* a;
        const char* b;
        const char* menu;
    };
    const ProfileBinding profiles[] = {
        {"/interaction_profiles/bytedance/pico_neo3_controller",
         "/input/aim/pose", "/input/trigger/value", "/input/squeeze/click",
         "/input/thumbstick", "/input/a/click", "/input/b/click", "/input/menu/click"},
        {"/interaction_profiles/bytedance/pico4_controller",
         "/input/aim/pose", "/input/trigger/value", "/input/squeeze/click",
         "/input/thumbstick", "/input/a/click", "/input/b/click", "/input/menu/click"},
        {"/interaction_profiles/pico/neo3_controller",
         "/input/aim/pose", "/input/trigger/value", "/input/squeeze/click",
         "/input/thumbstick", "/input/a/click", "/input/b/click", "/input/menu/click"},
        {"/interaction_profiles/khr/simple_controller",
         "/input/select/click", "/input/select/click", nullptr, nullptr, nullptr, nullptr, nullptr},
    };

    auto makeBinding = [&](XrAction action, const char* hand, const char* path,
                           std::vector<XrActionSuggestedBinding>& out) {
        if (!action || !path) return;
        char full[256];
        snprintf(full, sizeof(full), "%s%s", hand, path);
        XrPath p2 = XR_NULL_PATH;
        if (XR_FAILED(xrStringToPath(instance_, full, &p2))) return;
        out.push_back({action, p2});
    };

    auto suggest = [&](XrPath profilePath, std::vector<XrActionSuggestedBinding>& b) {
        if (b.empty()) return XR_ERROR_PATH_UNSUPPORTED;
        XrInteractionProfileSuggestedBinding sib{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sib.interactionProfile = profilePath;
        sib.countSuggestedBindings = (uint32_t)b.size();
        sib.suggestedBindings = b.data();
        return xrSuggestInteractionProfileBindings(instance_, &sib);
    };

    int boundProfiles = 0;
    for (const auto& p : profiles) {
        XrPath profilePath = XR_NULL_PATH;
        if (XR_FAILED(xrStringToPath(instance_, p.profile, &profilePath))) continue;

        std::vector<XrActionSuggestedBinding> all;
        for (const char* hand : {"/user/hand/left", "/user/hand/right"}) {
            makeBinding(aimAction_, hand, p.aim, all);
            makeBinding(triggerAction_, hand, p.trigger, all);
            makeBinding(squeezeAction_, hand, p.squeeze, all);
            makeBinding(stickAction_, hand, p.stick, all);
            makeBinding(aAction_, hand, p.a, all);
            makeBinding(bAction_, hand, p.b, all);
            makeBinding(menuAction_, hand, p.menu, all);
        }
        if (all.empty()) continue;

        XrResult r = suggest(profilePath, all);
        if (XR_SUCCEEDED(r)) {
            LOGI("suggest bindings %s -> OK (%zu bindings)", p.profile, all.size());
            ++boundProfiles;
            continue;
        }

        LOGW("suggest bindings %s -> %d, probing per-component", p.profile, r);
        // 整批被拒：逐条试，只保留 runtime 接受的
        std::vector<XrActionSuggestedBinding> good;
        for (const auto& b : all) {
            std::vector<XrActionSuggestedBinding> one{b};
            if (XR_SUCCEEDED(suggest(profilePath, one))) {
                good.push_back(b);
            } else {
                char buf[XR_MAX_PATH_LENGTH] = {0};
                uint32_t len = 0;
                xrPathToString(instance_, b.binding, sizeof(buf), &len, buf);
                LOGW("  rejected: %s", buf);
            }
        }
        if (!good.empty() && XR_SUCCEEDED(suggest(profilePath, good))) {
            LOGI("suggest bindings %s -> OK after filter (%zu/%zu)", p.profile, good.size(),
                 all.size());
            ++boundProfiles;
        }
    }
    LOGI("interaction profiles bound: %d", boundProfiles);

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &actionSet_;
    if (XR_FAILED(xrAttachSessionActionSets(session_, &attach))) {
        error_ = "action_attach_failed";
        return false;
    }

    for (int hand = 0; hand < 2; ++hand) {
        XrActionSpaceCreateInfo asci2{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asci2.action = aimAction_;
        asci2.subactionPath = XR_NULL_PATH;
        xrStringToPath(instance_, hand == 0 ? "/user/hand/left" : "/user/hand/right",
                       &asci2.subactionPath);
        asci2.poseInActionSpace.orientation = {0, 0, 0, 1};
        asci2.poseInActionSpace.position = {0, 0, 0};
        xrCreateActionSpace(session_, &asci2, &aimSpaces_[hand]);
    }
    return true;
}

bool XrBackend::pollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        switch (ev.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
                auto* sc = (XrEventDataSessionStateChanged*)&ev;
                sessionState_ = sc->state;
                LOGI("session state -> %d", (int)sc->state);
                if (sc->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    if (XR_SUCCEEDED(xrBeginSession(session_, &bi))) sessionRunning_ = true;
                } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                    sessionRunning_ = false;
                    xrEndSession(session_);
                } else if (sc->state == XR_SESSION_STATE_EXITING ||
                           sc->state == XR_SESSION_STATE_LOSS_PENDING) {
                    exitRequested_ = true;
                }
                break;
            }
            default:
                break;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    return !exitRequested_;
}

void XrBackend::syncActions() {
    if (!session_) return;
    XrActiveActionSet active{actionSet_, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    xrSyncActions(session_, &sync);
}

bool XrBackend::pollInput(XrControllerState out[2]) {
    if (!session_) return false;
    for (int hand = 0; hand < 2; ++hand) {
        out[hand] = XrControllerState{};
        XrPath sub = XR_NULL_PATH;
        xrStringToPath(instance_, hand == 0 ? "/user/hand/left" : "/user/hand/right", &sub);

        auto getBool = [&](XrAction action) {
            XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.action = action;
            gi.subactionPath = sub;
            if (XR_SUCCEEDED(xrGetActionStateBoolean(session_, &gi, &st)) && st.isActive)
                return st.currentState == XR_TRUE;
            return false;
        };
        auto getFloat = [&](XrAction action) {
            XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.action = action;
            gi.subactionPath = sub;
            if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &gi, &st)) && st.isActive)
                return st.currentState;
            return 0.f;
        };

        out[hand].trigger = getFloat(triggerAction_);
        out[hand].squeeze = getFloat(squeezeAction_);
        out[hand].a = getBool(aAction_);
        out[hand].b = getBool(bAction_);
        out[hand].menu = getBool(menuAction_);

        XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = stickAction_;
        gi.subactionPath = sub;
        if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &gi, &stick)) && stick.isActive) {
            out[hand].stickX = stick.currentState.x;
            out[hand].stickY = stick.currentState.y;
        }

        if (aimSpaces_[hand] != XR_NULL_HANDLE) {
            XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xrLocateSpace(aimSpaces_[hand], localSpace_, lastTime_, &loc)) &&
                (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
                out[hand].valid = true;
                out[hand].aimPos = toVec(loc.pose.position);
                out[hand].aimPos.y += floorOffsetY_;
                out[hand].aimRot = toQuat(loc.pose.orientation);
                out[hand].pos = out[hand].aimPos;
                out[hand].rot = out[hand].aimRot;
            }
        }
    }
    return true;
}

void XrBackend::requestRecenter() {
    if (localSpace_) {
        // LOCAL 空间不支持运行时重定心，重建参考空间即可
        xrDestroySpace(localSpace_);
        XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        rsci.poseInReferenceSpace.orientation = {0, 0, 0, 1};
        rsci.poseInReferenceSpace.position = {0, 0, 0};
        if (XR_FAILED(xrCreateReferenceSpace(session_, &rsci, &localSpace_)))
            LOGE("recenter: recreate LOCAL space failed");
    }
}

bool XrBackend::renderFrame(const std::function<void(int, const XrEyeView&)>& renderEye) {
    if (!session_) return false;
    if (!pollEvents()) return false;
    if (!sessionRunning_) {
        // 未就绪时短暂休眠，避免忙等
        return true;
    }

    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(session_, nullptr, &frameState))) return false;
    if (XR_FAILED(xrBeginFrame(session_, nullptr))) return false;
    lastTime_ = frameState.predictedDisplayTime;

    std::vector<XrView> views(2, {XR_TYPE_VIEW});
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = frameState.predictedDisplayTime;
    li.space = localSpace_;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    uint32_t viewCountOut = 0;
    XrResult vr = xrLocateViews(session_, &li, &vs, 2, &viewCountOut, views.data());
    if (XR_FAILED(vr)) {
        LOGE("xrLocateViews failed (%d)", vr);
        xrEndFrame(session_, nullptr);
        return true;
    }

    headPos_ = toVec(views[0].pose.position);
    headPos_.y += floorOffsetY_;
    headRot_ = toQuat(views[0].pose.orientation);

    syncActions();

    XrCompositionLayerProjectionView projViews[2] = {};
    projViews[0].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    projViews[1].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;

    for (int eye = 0; eye < 2; ++eye) {
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        uint32_t index = 0;
        if (XR_FAILED(xrAcquireSwapchainImage(swapchains_[eye], &acquire, &index))) {
            LOGE("acquire swapchain failed eye=%d", eye);
            xrEndFrame(session_, nullptr);
            return true;
        }
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(swapchains_[eye], &wait);

        glBindFramebuffer(GL_FRAMEBUFFER, fbos_[eye][index]);
        XrEyeView ev;
        Vec3 eyePos = toVec(views[eye].pose.position);
        eyePos.y += floorOffsetY_;
        ev.view = Mat4::fromQuatPos(toQuat(views[eye].pose.orientation), eyePos).inverse();
        ev.proj = projectionFromFov(views[eye].fov, 0.05f, 100.f);
        ev.width = width_;
        ev.height = height_;
        renderEye(eye, ev);

        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(swapchains_[eye], &release);

        projViews[eye].pose = views[eye].pose;
        projViews[eye].fov = views[eye].fov;
        projViews[eye].subImage.swapchain = swapchains_[eye];
        projViews[eye].subImage.imageArrayIndex = 0;
        projViews[eye].subImage.imageRect.offset = {0, 0};
        projViews[eye].subImage.imageRect.extent = {width_, height_};
    }

    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    layer.space = localSpace_;
    layer.viewCount = 2;
    layer.views = projViews;
    const XrCompositionLayerBaseHeader* layers[] = {(XrCompositionLayerBaseHeader*)&layer};
    XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
    endInfo.displayTime = frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    endInfo.layerCount = 1;
    endInfo.layers = layers;
    xrEndFrame(session_, &endInfo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

void XrBackend::shutdown() {
    if (session_) {
        xrEndSession(session_);
        xrDestroySession(session_);
        session_ = XR_NULL_HANDLE;
    }
    if (instance_) {
        xrDestroyInstance(instance_);
        instance_ = XR_NULL_HANDLE;
    }
}

}  // namespace av
