package com.avplay.vr

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.SurfaceTexture
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request

/**
 * 场景控制器：把「内容 + 播放状态」翻译成 native 的场景描述文本，
 * 并处理 native 回传的射线点击事件。
 *
 * 状态机：HOME（3D 卡片货架） <-> PLAYER（弧形巨幕）
 */
class SceneController(private val activity: Activity) {

    enum class Mode { HOME, PLAYER }

    private class Card(var item: ContentItem) {
        var posterId = 0
        var labelId = 0
    }

    private val engine = VideoEngine(activity)
    private val handler = Handler(Looper.getMainLooper())
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val http = OkHttpClient.Builder().build()

    private var cards: List<Card> = emptyList()
    private var mode = Mode.HOME
    private var focus = 0
    private var projection = 0      // 0 弧幕 1 180° 2 360°
    private var stereo = 0          // 0 单目 1 SBS 2 TB
    private var distance = 3.2f
    private var aspect = 16f / 9f
    private var playing = false
    private var hudId = 0
    private val btnIds = IntArray(5)
    private var status = ""
    private var message = ""

    var onPickFile: (() -> Unit)? = null

    fun start() {
        cards = ContentStore.load(activity).map { Card(it) }
        uploadChrome()
        cards.forEachIndexed { i, c ->
            c.labelId = NativeBridge.nativeUploadBitmap(TextBitmap.label(c.item.title))
            c.posterId = NativeBridge.nativeUploadBitmap(TextBitmap.poster(c.item.title, i))
            loadPoster(c, i)
        }
        engine.onVideoSize = { w, h ->
            handler.post {
                if (w > 0 && h > 0) {
                    aspect = w.toFloat() / h.toFloat()
                    compose()
                }
            }
        }
        engine.onPlayingChanged = { p ->
            handler.post {
                playing = p
                compose()
            }
        }
        engine.onError = { e ->
            handler.post {
                message = "播放失败: $e"
                compose()
            }
        }
        // SurfaceTexture 由 native 渲染线程创建，这里切回主线程再交给 ExoPlayer（线程亲和）
        NativeBridge.videoSurfaceListener = { st: SurfaceTexture ->
            handler.post { runCatching { engine.attachTexture(st) } }
        }
        compose()
    }

    // ---- 遥感/触摸点击事件（由 native 很线程回调，切到主线程）----
    fun onEvent(text: String) {
        handler.post {
            when {
                text.startsWith("select:") -> {
                    val idx = text.substringAfter(':').toIntOrNull() ?: return@post
                    selectItem(idx)
                }
                text.startsWith("button:") -> {
                    val idx = text.substringAfter(':').toIntOrNull() ?: return@post
                    onButton(idx)
                }
                text == "toggle" -> {
                    engine.toggle()
                    compose()
                }
                text == "tap" -> {
                    if (mode == Mode.HOME) selectItem(focus) else engine.toggle()
                    compose()
                }
                text == "recenter" -> Unit
            }
        }
    }

    private fun selectItem(index: Int) {
        val card = cards.getOrNull(index) ?: return
        focus = index
        val item = card.item
        if (item.stream.startsWith("http")) {
            openPlayer(item.stream, item.headers)
        } else {
            message = "该卡片未绑定播放源，用工具栏「文件」选择本地视频"
            compose()
        }
    }

    private fun onButton(index: Int) {
        when (index) {
            0 -> engine.toggle()
            1 -> backToHome()
            2 -> NativeBridge.recenter()
            3 -> cycleFormat()
            4 -> onPickFile?.invoke()
        }
        compose()
    }

    fun cycleFormat() {
        // 依次：弧幕单目 -> 180 单目 -> 360 单目 -> 弧幕SBS -> 弧幕TB -> 回弧幕单目
        when {
            projection == 0 && stereo == 0 -> projection = 1
            projection == 1 && stereo == 0 -> projection = 2
            projection == 2 && stereo == 0 -> { projection = 0; stereo = 1 }
            projection == 0 && stereo == 1 -> { stereo = 2 }
            else -> { projection = 0; stereo = 0 }
        }
        message = formatLabel()
        compose()
    }

    private fun formatLabel(): String = when {
        projection == 1 -> "180° 穹顶"
        projection == 2 -> "360° 球幕"
        stereo == 1 -> "弧幕 · 左右3D"
        stereo == 2 -> "弧幕 · 上下3D"
        else -> "弧幕 · 2D"
    }

    fun playLocal(uri: Uri) {
        openPlayer(uri.toString(), emptyMap())
    }

    private fun openPlayer(stream: String, headers: Map<String, String>) {
        mode = Mode.PLAYER
        message = ""
        engine.play(Uri.parse(stream), headers)
        playing = true
        compose()
    }

    private fun backToHome() {
        engine.stop()
        mode = Mode.HOME
        playing = false
        compose()
    }

    // ---- 纹理 ----
    private fun uploadChrome() {
        if (hudId != 0) NativeBridge.nativeReleaseTexture(hudId)
        val labels = listOf("播放", "返回", "回中", "格式", "文件")
        labels.forEachIndexed { i, s ->
            if (btnIds[i] == 0) btnIds[i] = NativeBridge.nativeUploadBitmap(TextBitmap.button(s))
        }
    }

    private fun loadPoster(card: Card, index: Int) {
        val url = card.item.poster ?: return
        scope.launch {
            val bmp = runCatching {
                if (url.startsWith("http")) {
                    http.newCall(Request.Builder().url(url).build()).execute().use { resp ->
                        BitmapFactory.decodeStream(resp.body?.byteStream())
                    }
                } else {
                    BitmapFactory.decodeFile(url)
                }
            }.getOrNull() ?: return@launch
            val scaled = Bitmap.createScaledBitmap(bmp, 512, 736, true)
            withContext(Dispatchers.Main) {
                val id = NativeBridge.nativeUploadBitmap(scaled)
                if (card.posterId != 0) NativeBridge.nativeReleaseTexture(card.posterId)
                card.posterId = id
                compose()
            }
        }
    }

    // ---- 场景文本 ----
    private fun statusLine(): String {
        if (status.isEmpty()) status = runCatching { NativeBridge.nativeStatus() }.getOrDefault("")
        val base = if (status.startsWith("OpenXR")) "OpenXR 已接管 · 真 6DoF" else "渲染回退模式"
        return if (message.isNotEmpty()) "$base | $message" else base
    }

    fun refreshStatus() {
        status = runCatching { NativeBridge.nativeStatus() }.getOrDefault("")
        compose()
    }

    fun compose() {
        val sb = StringBuilder()
        when (mode) {
            Mode.HOME -> {
                sb.append("mode home\n")
                sb.append("focus $focus\n")
                cards.forEachIndexed { i, c ->
                    sb.append("item tex=${c.posterId} label=${c.labelId} sel=${if (i == focus) 1 else 0} playable=1\n")
                }
            }
            Mode.PLAYER -> {
                sb.append("mode player\n")
                sb.append("screen tex=0 ext=1 aspect=%.4f proj=%d stereo=%d dist=%.2f playing=%d\n"
                    .format(aspect, projection, stereo, distance, if (playing) 1 else 0))
            }
        }
        for (i in 0 until 5) sb.append("btn $i tex=${btnIds[i]}\n")
        if (hudId != 0) NativeBridge.nativeReleaseTexture(hudId)
        val hudText = when (mode) {
            Mode.HOME -> statusLine() + "  ·  卡片 " + (focus + 1) + "/" + cards.size
            Mode.PLAYER -> statusLine() + "  ·  " + formatLabel()
        }
        hudId = NativeBridge.nativeUploadBitmap(TextBitmap.hud(hudText))
        sb.append("hud tex=$hudId\n")
        sb.append("headtrack 0\n")   // 回退渲染下固定视角；Pico 上由 OpenXR 提供 6DoF
        sb.append("fade 1.0\n")
        NativeBridge.nativeSetScene(sb.toString())
        Log.d("AvPlayVR", "scene: ${mode} focus=${focus} cards=${cards.size}")
    }

    fun setFocus(index: Int) {
        focus = index.coerceIn(0, (cards.size - 1).coerceAtLeast(0))
        compose()
    }

    fun currentFocus(): Int = focus

    fun shutdown() {
        engine.release()
    }
}
