# Pico Neo 3 适配说明

## 1. 设备画像

| 项 | 值 | 对本项目的影响 |
|---|---|---|
| SoC | 骁龙 XR2 | 双 1832×1920 @72/90Hz，MSAA 预算约 4x；本项目默认 1x 交换链 + 简单着色，留足余量 |
| 系统 | Pico OS 4.x，底层 Android 10（API 29） | `minSdk = 29`；无 Android 11+ 的 `queries` 限制，但仍显式声明 runtime 服务可见性 |
| 显示 | 单眼 1832×1920，合计约 3664×1920 | 交换链尺寸直接取 `xrEnumerateViewConfigurationViews` 的 recommended 尺寸，不写死 |
| 追踪 | 6DoF 头显 + 两颗 6DoF 手柄 | OpenXR `aim` 姿态驱动射线，扳机为点击；同时保留 A/B/Menu/摇杆绑定 |
| 立体 | 双目，IPD 软件可调 | 每眼独立 view/proj，来自 `xrLocateViews`，不做自算畸变（交给系统合成器） |
| 运行模式 | 应用默认以 2D 面板呈现，除非声明为 VR 应用 | 见下方 manifest 关键项 |

## 2. manifest 关键项

```xml
<uses-feature android:glEsVersion="0x00030000" android:required="true" />
<uses-feature android:name="android.hardware.vr.headtracking" android:required="false" android:version="1" />

<queries>
  <intent><action android:name="org.khronos.openxr.OpenXRRuntimeService" /></intent>
</queries>

<application ...>
  <meta-data android:name="pvr.app.type" android:value="vr" />          <!-- 关键：别被塞进 2D 面板 -->
  <meta-data android:name="pvr.display.orientation" android:value="landscape" />
  <meta-data android:name="pvr.sdk.version" android:value="1.0.0" />
  <meta-data android:name="pvr.controller.layout" android:value="pico_neo3" />

  <activity android:name=".MainActivity"
      android:screenOrientation="landscape"
      android:resizeableActivity="false"
      android:configChanges="orientation|keyboard|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode|density" />
</application>
```

- `pvr.app.type=vr`：告诉 Pico OS 这是 VR 应用，不走「2D 面板 + 平面投屏」那条路径。
- `resizeableActivity=false`：不要在分屏/自由窗口里被缩放成平面窗口。
- `screenOrientation=landscape`：横屏生命周期，避免旋转时重建 Surface。
- `<queries>` 里的 OpenXR runtime service action：Android 11+ 上 loader 需要能看到 runtime 组件。

> `pvr.*` 这些 meta-data 来自 Pico 系应用（Unity/原生）的既有约定；不同 PUI 版本可能有差异。
> 应用内 HUD 会直接打印 `OpenXR: <runtime name> <version>` 或 `Fallback (<reason>)`，
> 现场一眼就能判断到底有没有进 VR 通道，不需要猜。

## 3. 启动链路

```
MainActivity.onCreate
  └─ SurfaceView（全屏、无状态栏、keepScreenOn）
       └─ surfaceCreated
            ├─ NativeBridge.setSurface(surface)   // 只给回退渲染用
            ├─ NativeBridge.start()               // 起 native 渲染线程
            └─ SceneController.start()            // 上传纹理 + 推场景

native 渲染线程 (vr_app.cpp)
  ├─ EGL 初始化（ES3 + 窗口 surface）
  ├─ XrBackend::init
  │    ├─ xrInitializeLoaderKHR(vm, activity)          ← Android 必需
  │    ├─ xrCreateInstance(XR_KHR_android_create_instance + XR_KHR_opengl_es_enable)
  │    ├─ xrGetSystem(HMD) / 视图配置 / 交换链（GL 纹理 + 自建 FBO + 深度）
  │    ├─ 动作集：aim/grip/trigger/squeeze/thumbstick/a/b/menu
  │    │    绑定 bytedance/pico_neo3_controller → *_4_controller → khr/simple_controller
  │    └─ xrCreateSession（GLES 图形绑定）
  ├─ 成功 → 每帧 xrWaitFrame → xrLocateViews → 每眼 acquire/render/release → xrEndFrame
  └─ 失败 → 窗口 surface 单目渲染 + HeadTracker 姿态（HUD 显示 Fallback 原因）
```

## 4. 性能与舒适度

- 交换链格式优先 `GL_SRGB8_ALPHA8`，否则回退 `GL_RGBA8`。
- 深度用自建 `GL_DEPTH_COMPONENT24` 渲染缓冲，允许在交换链 FBO 上直接挂载。
- 场景几何极小：单位四边形 + 48 段弧带 + 64×32 球，全部静态 VBO，每帧只画十几个 draw call。
- 天空是**全屏三角形 + 射线重建**，没有球体网格，也不采样贴图。
- 淡入淡出是头锁黑色 quad，模式/焦点切换时插值，避免硬切。
- 没有人工移动（无摇杆位移），只做原地观看 + 幕布距离/格式调整，不会晕。

## 5. 手柄绑定（Pico Neo 3）

| 动作 | 路径 | 用途 |
|---|---|---|
| aim_pose | `/user/hand/*/input/aim/pose` | 射线起点与方向 |
| trigger | `/user/hand/*/input/trigger/value` | 点击（>0.6 触发，边沿检测） |
| squeeze | `/user/hand/*/input/squeeze/click` | 预留（长按菜单/快捷） |
| thumbstick | `/user/hand/*/input/thumbstick` | 预留（货架滚动） |
| a / b / menu | `/user/hand/*/input/a|b|menu/click` | 预留 |

交互配置按 `bytedance/pico_neo3_controller` → `bytedance/pico_4_controller` → `khr/simple_controller`
依次建议绑定，任一 profile 命中即可工作；绑定失败只影响动作，不影响画面。

## 6. 安装与真机验证清单

```powershell
adb connect 192.168.x.x:5555
adb install -r app\build\outputs\apk\debug\app-debug.apk
adb shell am start -n com.avplay.vr/.MainActivity
adb logcat -s avplayvr:V
```

logcat 里应当看到：

```
avplayvr: render loop start
avplayvr: GL: OpenGL ES 3.2 ... / Adreno
avplayvr: renderer ready
avplayvr: XR runtime: <Pico runtime> <ver>
avplayvr: XR system: <device>
avplayvr: swapchain format = 0x... 
avplayvr: suggest bindings /interaction_profiles/bytedance/pico_neo3_controller -> 0
avplayvr: session state -> 3 (READY) ...
```

现场自检顺序：

1. HUD 显示 `OpenXR 已接管 · 真 6DoF` → 已进 VR 通道；显示 `渲染回退模式` → 系统仍在 2D 面板/无 runtime。
2. 转头：画面应随头动（不是整块平面跟着动）。
3. 手柄射线：应能指到卡片并高亮；扳机选中，进入弧形幕布。
4. 工具栏「格式」切换 180°/360°，画面应包裹视野。
5. 「返回」回到货架；「回中」视角归位。

## 7. 已知边界

- OpenXR 路径在实机侧的最终确认（runtime 版本、手柄 profile、刷新率）需要在 Pico Neo 3 上跑一次；
  代码里所有分支都有日志，失败会明确打印原因。
- Pico 的 OpenXR runtime 若不支持 `XR_KHR_opengl_es_enable`（极老 PUI），会落到回退渲染 —— 此时仍是
  全屏立体内容，但由系统按 2D 面板呈现；升级 PUI 后即可进入 VR 通道。
- 目前没有做 foveated rendering / 动态分辨率；Neo 3 上单目 1832×1920 + 简单着色余量充足，后续可加
  `XR_FB_foveation`（Pico 支持）进一步降负载。
