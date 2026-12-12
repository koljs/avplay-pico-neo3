# 架构说明

## 1. 线程模型

```
主线程 (Kotlin)
  MainActivity / SceneController / ExoPlayer / Bitmap 生成
      │  nativeSetScene(String)          ↓ 场景描述
      │  nativeUploadBitmap(Bitmap) -> id ↓ 纹理请求
      │  onEvent(String)                 ↑ 交互事件
      │  onVideoSurface(SurfaceTexture)  ↑ 视频纹理回调
渲染线程 (C++, vr_app.cpp)
  EGL / OpenXR 帧循环 / GL 绘制 / SurfaceTexture::updateTexImage
IO 线程 (Kotlin coroutines)
  OkHttp 拉封面
```

- 只有渲染线程碰 GL。Kotlin 通过 `nativeUploadBitmap` 把 Bitmap 放进待上传队列，渲管线在下一帧开头
  把它变成 GL 纹理（`appUploadBitmapImpl`）。
- 场景状态由 `g_mutex` 保护；渲染时先拷一份 `SceneState snap` 再绘制，避免长时间持锁。
- 视频的 `SurfaceTexture` 必须在 GL 线程创建（构造时绑定当前 GL 上下文，`updateTexImage` 也必须在同上下文），
  创建完把对象回调给 Kotlin，由主线程交给 ExoPlayer —— ExoPlayer 有线程亲和，不能跨线程调用。

## 2. 场景文本协议

Kotlin 每帧不通信，只在状态变化时推一份完整描述（行文本，解析在 `vr_app.cpp::parseScene`）：

```
mode home                     // home | player | browse | settings
focus 2                       // 焦点卡片索引
item tex=7 label=8 sel=0 playable=1      // 每张卡片一行，顺序即索引
screen tex=0 ext=1 aspect=1.7778 proj=0 stereo=0 dist=3.20 playing=1
btn 0 tex=11                  // 工具栏 5 个按钮，各自一行
hud tex=18                    // 头锁状态条
headtrack 0                   // 回退渲染是否使用传感器姿态
fade 1.0
```

要点：

- 传的是**纹理 id**（`nativeUploadBitmap` 返回的句柄），不是 GL 纹理名。真正的 GL 纹理在绘制时通过
  `texForId(id)` 查表得到，这样「上传请求」与「绘制」之间不会因为上传还没执行而拿到 0。
- `ext=1` 表示幕布采样的是 `GL_TEXTURE_EXTERNAL_OES`（MediaCodec 输出）。
- `proj`：0 弧形平面幕、1 180° 穹顶、2 360° 球幕。
- `stereo`：0 单目、1 左右分屏（SBS）、2 上下分屏（TB）。分屏在着色器里用 `uUvScale/uUvOffset`
  按眼别取半幅，双眼各自看到正确的一半。

## 3. 渲染管线

单帧顺序（每眼各画一遍）：

```
glClear
  → drawSky         全屏三角形，用 inv(VP) 反算视线方向，程序化渐变 + 哈希星点
  → drawFloor       14m×14m 面片，fwidth 抗锯齿网格，按距离淡出
  → 卡片货架        每张卡片：光晕 → 封面（圆角 SDF 裁剪）→ 焦点卡下方标题
  → 工具栏          底板 + 图标纹理，命中时高亮描边
  → 幕布            弧形带 / 半球 / 整球，按 proj+stereo 采样
  → 射线指针        沿 aim 方向的细光束 + 命中光点
  → HUD             头锁状态条（相机基向量从 view 矩阵反解）
  → 淡入淡出        头锁黑色 quad，alpha = 1-fade
```

着色器共 4 个程序：`sky`（无顶点属性，全屏三角）、`floor`（网格）、`mesh`（2D 纹理 + 圆角 SDF）、
`meshExt`（`samplerExternalOES` 视频）。所有 2D 纹理在采样时做 `uv.y = 1-uv.y`，
因为 Android Bitmap 自上而下，而 GL 纹理原点在左下。

### 圆角与描边

卡片/按钮都不是贴图做圆角，而是片元着色器里的圆角矩形 SDF：

```glsl
float d = sdRoundBox((vUv-0.5)*uSize, uSize*0.5, radius);
col.a *= 1.0 - smoothstep(-aa, aa, d);
col.rgb += smoothstep(-aa*4.0, 0.0, -abs(d)) * uHighlight * 蓝色;
```

这样任意尺寸都清晰，焦点高亮也只是把 `uHighlight` 从 0 拉到 1。

### 空间布局（米）

| 元素 | 位置 | 尺寸 |
|---|---|---|
| 卡片货架 | 半径 2.45，高度 1.55，相邻 0.125 rad | 0.50×0.72，焦点 1.14× |
| 弧形幕布 | 中心前 2.0~6.0（默认 3.2），高度 1.55 | 高 = 距离×0.62，宽 = 高×画面比 |
| 工具栏 | 半径 2.0，高度 0.80，5 个按钮间隔 0.105 rad | 0.17×0.17 |
| 射线 | 控制器 aim 起点，长 2.6 | 7mm 宽 |
| HUD | 头锁 0.9m，左下偏移 | 0.68×0.10 |

## 4. OpenXR 接入

`xr_backend.cpp` 负责：

1. `xrInitializeLoaderKHR`（Android 必需，传 `applicationVM` + `applicationContext`）
2. 检查 `XR_KHR_android_create_instance` / `XR_KHR_opengl_es_enable` 是否存在，缺失即判定「无 runtime」
3. 建实例 / 系统 / 视图配置，交换链取 recommended 尺寸，格式优先 `GL_SRGB8_ALPHA8`
4. 每个交换链图像自建 FBO + `DEPTH_COMPONENT24` 渲染缓冲
5. 动作集 + Pico profile 绑定 + `xrAttachSessionActionSets`
6. 帧循环：`xrWaitFrame → xrBeginFrame → xrLocateViews → 每眼 acquire/[渲染]/release → xrEndFrame`
7. 会话状态机：`READY → xrBeginSession`、`STOPPING → xrEndSession`、`EXITING/LOSS_PENDING → 退出`

姿态来源：

- 头：`xrLocateViews` 的 `views[0].pose`（world-from-eye），取位置 + 四元数（HUD 与指针基向量用）
- 手：`xrLocateSpace(aimSpace, localSpace, predictedDisplayTime)`，同时读 trigger/squeeze/stick/按钮状态

## 5. 回退渲染

没有 OpenXR runtime 时（手机、模拟器、老 PUI）：

- 用窗口 surface 直接渲一帧单目画面（透视 80°，相机在 y=1.6）
- 姿态可来自 `HeadTracker`（陀螺仪积分 + 重力慢校正），也可固定（`headtrack 0`）
- 交互退化为「视线中心 = 射线」，触摸/回车 = 点击

这条路径的存在是为了**可验证性**：不必上头显也能确认场景、纹理、播放、状态机都是对的。

## 6. 扩展点

| 想加什么 | 改哪里 |
|---|---|
| 新的字幕/信息面板 | `SceneState` 加字段 + `parseScene` 加一行协议 + `Renderer::draw` 里加一个 quad |
| 摇杆滚动货架 | `xr_backend::pollInput` 已有 `stickX/Y`，在 `vr_app` 里发 `nav` 事件给 Kotlin |
| 屏幕跟随/固定 | `screenFrame()` 里把中心从世界系换成头系 |
| 播放进度条 | 复用卡片 quad 体系，Kotlin 上传一张进度条纹理 + 事件回传 seek |
| foveated rendering | 拿到 `XR_FB_foveation` 函数指针后给每个 swapchain 设 profile |
