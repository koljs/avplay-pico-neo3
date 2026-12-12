# AVPlay VR · Pico Neo 3 沉浸版

在上游 [`koljs/avplay-clone`](https://github.com/koljs/avplay-clone)（AvPlay v2.3.2 去广告复刻工程）的基础上，
另起一个**专为 Pico Neo 3 写的原生 VR 应用**：界面不再是「手机 2D 界面投到虚拟大屏」，而是像原生 VR 应用那样
—— 360° 环境、弧形卡片货架、弧形巨幕、手柄射线交互、真 6DoF。

```
┌────────────────────────────────────────────────────────────┐
│  星海环境（程序化天空 + 地面网格 + 地平线冷光）              │
│                                                            │
│      [卡片01] [02] [03] [04] [05] [06]   ← 3D 弧形货架       │
│          ↑ 焦点卡片放大 + 蓝色光晕 + 下方标题                │
│                                                            │
│        ╭────────── 弧形巨幕（2D/180°/360°/SBS/TB）────────╮ │
│        ╰──────────────────────────────────────────────────╯ │
│        [播放] [返回] [回中] [格式] [文件]  ← 空间工具栏       │
│  HUD: OpenXR 已接管 · 真 6DoF · 弧幕 2D                      │
└────────────────────────────────────────────────────────────┘
```

## 1. 这个版本解决了什么

| 上游（手机版） | 本仓库（Pico Neo 3） |
|---|---|
| Jetpack Compose 2D 界面，侧载后在头显里只是「2D 面板」 | 原生 GLES3 立体渲染，OpenXR 会话，系统按 VR 应用合成 |
| 触摸 / 手机手势 | 手柄射线 + 扳机，双 6DoF 手柄姿态 |
| 无环境、无空间感 | 程序化星海环境 + 弧形货架 + 弧形幕布 + 空间工具栏 |
| 视频只能铺满平面 | 2D 弧幕 / 180° 穹顶 / 360° 球幕 / 左右 3D / 上下 3D |
| 无头动视差 | OpenXR 每眼 view/proj + 交换链，头部转动即真实视角 |

实际运行画面（回退渲染模式，真机截图）：

| 首页弧形货架 | 弧形巨幕播放 |
|---|---|
| ![home](docs/media/home.png) | ![player](docs/media/player.png) |

| 180° 穹顶 | 360° 球幕 |
|---|---|
| ![dome](docs/media/dome180.png) | ![sphere](docs/media/sphere360.png) |


## 2. 技术栈

- **Kotlin**：生命周期、ExoPlayer 播放、内容源、Bitmap 文字/封面生成、事件状态机
- **C++17 + OpenGL ES 3.0**：全部渲染（天空、地面、卡片、幕布、工具栏、射线、HUD、淡入淡出）
- **OpenXR**：Khronos loader 以源码形式 vendored（`app/src/main/cpp/openxr`，Apache-2.0），
  运行时绑定 Pico OS 的 OpenXR runtime；`XR_KHR_opengl_es_enable` 交换链 + `XR_KHR_android_create_instance`
- **Media3 / ExoPlayer**：HLS / 渐进式 / 本地文件，解码到 `SurfaceTexture`（外部 OES 纹理）后直接进 GL
- **回退渲染**：没有 OpenXR runtime 的环境（开发机、手机、模拟器）自动切到内置单目渲染 + 传感器姿态，
  保证任何设备都能跑起来看效果，不会黑屏

## 3. 构建

环境要求：JDK 17、Android SDK（compileSdk 34、build-tools 34、NDK 25+、CMake 3.22）、Gradle 8.2。

```powershell
$env:JAVA_HOME = "C:\Program Files\Eclipse Adoptium\jdk-17.0.18.8-hotspot"
$env:ANDROID_HOME = "D:\sdk"
gradle :app:assembleDebug
# 产物：app/build/outputs/apk/debug/app-debug.apk
```

或直接：

```powershell
./tools/build.ps1
```

签名复用上游 `debug.keystore`（`androiddebugkey` / `android`），与上游 sideload 流程一致。

## 4. 安装到 Pico Neo 3

```powershell
adb connect <PICO_IP>:5555
adb install -r app\build\outputs\apk\debug\app-debug.apk
adb shell am start -n com.avplay.vr/.MainActivity
```

Pico Neo 3（PUI 4.x / Android 10）打开开发者模式后即可 sideload。首次进入如果被系统当成 2D 应用，
检查 `AndroidManifest.xml` 里的 `pvr.app.type=vr` 是否被系统识别（见 `docs/PICO-NEO3.md`）。

## 5. 操作

| 输入 | 作用 |
|---|---|
| 手柄射线 + 扳机 | 点选卡片 / 工具栏按钮 |
| 扳机（播放画面内） | 播放 / 暂停 |
| 工具栏「返回」 | 回到首页货架 |
| 工具栏「回中」 | 重建 LOCAL 参考空间（视角归位） |
| 工具栏「格式」 | 弧幕2D → 180°穹顶 → 360°球幕 → 弧幕左右3D → 弧幕上下3D → 循环 |
| 工具栏「文件」 | 系统文件选择器选本地视频 |
| 手机/开发机 | 触摸=点击；方向键=切换焦点；MENU=切换格式 |

## 6. 内容源

默认内置 6 张演示卡片（含公开 HLS 测试流），离线即可看到完整沉浸界面。

接真实内容用 `feed.json`：

```json
{
  "items": [
    {
      "title": "片名",
      "subtitle": "副标题",
      "stream": "https://example.com/master.m3u8",
      "poster": "https://example.com/cover.jpg",
      "headers": { "Referer": "https://example.com/video/123/" }
    }
  ]
}
```

推送到设备：

```powershell
adb push feed.json /sdcard/Android/data/com.avplay.vr/files/feed.json
```

字段与上游接口的对应关系（JavDB / 黄果园 / AV01 / XChina / SGPi）见 [`docs/CONTENT-FEED.md`](docs/CONTENT-FEED.md)。
`headers` 用于黄果园播放头那类需要 `Referer` 的源。

## 7. 目录结构

```
app/src/main/
  AndroidManifest.xml            Pico VR 声明（pvr.app.type=vr）、OpenXR runtime 可见性
  cpp/
    CMakeLists.txt               构建 OpenXR loader + avplayvr.so
    openxr/                      Khronos OpenXR-SDK（vendored，Apache-2.0）
    src/
      math3d.h                   列主序 Mat4 / Vec3 / Quat
      app.h                      SceneState / SceneItem / AimRay 等共享结构
      gl_scene.h/.cpp            场景渲染器（天空、地面、弧形货架、幕布、工具栏、射线、HUD）
      xr_backend.h/.cpp          OpenXR 实例/会话/交换链/动作/帧循环
      vr_app.cpp                 渲染线程、EGL、纹理注册表、场景文本协议、输入分发
      jni_bridge.cpp             JNI 门面
  java/com/avplay/vr/
    MainActivity.kt              宿主 Activity（Surface + 输入）
    NativeBridge.kt              JNI 门面 + native→Kotlin 回调
    SceneController.kt           状态机：货架 <-> 播放器；场景文本编排；事件处理
    VideoEngine.kt               ExoPlayer -> SurfaceTexture
    HeadTracker.kt               回退模式的陀螺仪姿态融合
    TextBitmap.kt                Canvas 文字/封面 -> 位图纹理
    ContentStore.kt              feed.json / 演示内容
docs/                            架构、设备适配、内容源字段映射
tools/                           构建 / 安装 / 推送内容脚本
```

## 8. 验证状态

- [x] 完整编译出 arm64-v8a APK（OpenXR loader + GLES 渲染 + ExoPlayer）
- [x] 回退渲染在真机（Xiaomi Android 14）跑通：天空/地面/卡片货架/标题/HUD/工具栏/射线全部正常
- [x] ExoPlayer → SurfaceTexture → 弧形幕布 播放公开 HLS 流成功（回退渲染下截图验证）
- [x] 场景文本协议、纹理上传、事件回传链路联调通过
- [ ] OpenXR 路径需在 Pico Neo 3 实机确认（runtime 名称/刷新率/手柄绑定为 Pico 交互配置）
      —— 应用内 HUD 会直接显示 `OpenXR: <runtime> <version>` 或 `Fallback (<reason>)`，便于现场判断

## 9. 许可

- 本仓库代码：MIT
- `app/src/main/cpp/openxr/`：Khronos OpenXR-SDK，Apache-2.0（原样保留 `LICENSE`）
- 上游 avplay-clone 为逆向复刻工程，接口与补丁说明仅作交叉参考，本仓库不含上游反编译产物
