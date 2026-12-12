package com.avplay.vr

import android.content.Context
import org.json.JSONObject
import java.io.File

/**
 * 内容源。
 *
 * 1) 优先读 /sdcard/Android/data/com.avplay.vr/files/feed.json：
 *    {
 *      "items": [
 *        {"title": "...", "subtitle": "...", "stream": "https://.../index.m3u8",
 *         "poster": "https://.../cover.jpg"}
 *      ]
 *    }
 *    poster 支持 http(s) 与本地绝对路径。
 *    这个文件可以由上游 avplay-clone 的接口层（JavDB / 黄果园 / AV01 / XChina）生成后 push 进设备。
 *
 * 2) 没有 feed.json 时用内置演示卡片 + 公开 HLS 测试流，保证离线也能看到完整沉浸界面。
 */
data class ContentItem(
    val title: String,
    val subtitle: String,
    val stream: String,
    val poster: String?,
    val headers: Map<String, String> = emptyMap()
)

object ContentStore {

    private const val DEMO_HLS = "https://test-streams.mux.dev/x36xhzz/x36xhzz.m3u8"

    fun feedFile(ctx: Context): File =
        File(ctx.getExternalFilesDir(null) ?: ctx.filesDir, "feed.json")

    fun load(ctx: Context): List<ContentItem> {
        val file = feedFile(ctx)
        if (file.exists()) {
            runCatching {
                val json = JSONObject(file.readText())
                val arr = json.optJSONArray("items") ?: return@runCatching emptyList()
                val list = ArrayList<ContentItem>()
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    val headers = HashMap<String, String>()
                    o.optJSONObject("headers")?.let { h ->
                        h.keys().forEach { k -> headers[k] = h.getString(k) }
                    }
                    list.add(
                        ContentItem(
                            title = o.optString("title", "未命名"),
                            subtitle = o.optString("subtitle", ""),
                            stream = o.optString("stream", ""),
                            poster = o.optString("poster", "").ifBlank { null },
                            headers = headers
                        )
                    )
                }
                list
            }.getOrNull()?.takeIf { it.isNotEmpty() }?.let { return it }
        }
        return demo()
    }

    fun demo(): List<ContentItem> = listOf(
        ContentItem("演示流 · HLS", "2D 平面 / 180° / 360° 可切换", DEMO_HLS, null),
        ContentItem("本地视频", "工具栏「文件」按钮选择设备内的视频", "", null),
        ContentItem("沉浸式影院", "弧形巨幕 + 星海环境", DEMO_HLS, null),
        ContentItem("立体 3D 片源", "左右分屏 SBS / 上下分屏 TB", DEMO_HLS, null),
        ContentItem("180° 全景", "半球穹顶播放模式", DEMO_HLS, null),
        ContentItem("360° 球幕", "整球包裹播放模式", DEMO_HLS, null)
    )
}
