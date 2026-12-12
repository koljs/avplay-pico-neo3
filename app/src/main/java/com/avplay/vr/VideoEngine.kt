package com.avplay.vr

import android.content.Context
import android.graphics.SurfaceTexture
import android.net.Uri
import android.view.Surface
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.common.VideoSize
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.common.util.UnstableApi

/**
 * 播放引擎：ExoPlayer -> SurfaceTexture(外部 OES 纹理) -> native 立体幕布。
 * 视频不解码到任何 Android View，直接进 GL，保证在头显里是真正的 VR 画面。
 */
@UnstableApi
class VideoEngine(private val ctx: Context) {

    private var player: ExoPlayer? = null
    private var surface: Surface? = null
    private var surfaceTexture: SurfaceTexture? = null
    private var currentHeaders: Map<String, String> = emptyMap()

    var onVideoSize: ((width: Int, height: Int) -> Unit)? = null
    var onPlayingChanged: ((Boolean) -> Unit)? = null
    var onError: ((String) -> Unit)? = null
    var onEnded: (() -> Unit)? = null

    fun attachTexture(st: SurfaceTexture) {
        surfaceTexture = st
        surface?.release()
        surface = Surface(st)
        player?.setVideoSurface(surface)
    }

    private fun buildPlayer(headers: Map<String, String>): ExoPlayer {
        val http = DefaultHttpDataSource.Factory()
            .setAllowCrossProtocolRedirects(true)
            .setDefaultRequestProperties(headers)
            .setUserAgent("AvPlayVR/1.0 (Pico Neo 3)")
        val p = ExoPlayer.Builder(ctx)
            .setMediaSourceFactory(DefaultMediaSourceFactory(http))
            .build()
        p.addListener(object : Player.Listener {
            override fun onVideoSizeChanged(videoSize: VideoSize) {
                if (videoSize.width > 0 && videoSize.height > 0) {
                    onVideoSize?.invoke(videoSize.width, videoSize.height)
                }
            }

            override fun onIsPlayingChanged(isPlaying: Boolean) {
                onPlayingChanged?.invoke(isPlaying)
            }

            override fun onPlaybackStateChanged(playbackState: Int) {
                if (playbackState == Player.STATE_ENDED) onEnded?.invoke()
            }

            override fun onPlayerError(error: androidx.media3.common.PlaybackException) {
                onError?.invoke(error.errorCodeName + ": " + (error.message ?: ""))
            }
        })
        surface?.let { p.setVideoSurface(it) }
        p.repeatMode = Player.REPEAT_MODE_OFF
        player = p
        return p
    }

    fun play(uri: Uri, headers: Map<String, String> = emptyMap()) {
        if (player != null && headers != currentHeaders) {
            player?.release()
            player = null
        }
        currentHeaders = headers
        player = player ?: buildPlayer(headers)
        player!!.apply {
            val item = MediaItem.Builder().setUri(uri).build()
            setMediaItem(item)
            prepare()
            playWhenReady = true
        }
    }

    fun toggle() {
        val p = player ?: return
        if (p.isPlaying) p.pause() else p.play()
    }

    fun pause() = player?.pause()
    fun resume() = player?.play()
    fun stop() {
        player?.stop()
    }

    fun release() {
        player?.release()
        player = null
        surface?.release()
        surface = null
    }

    val isPlaying: Boolean get() = player?.isPlaying == true
    val durationMs: Long get() = player?.duration?.coerceAtLeast(0) ?: 0
    val positionMs: Long get() = player?.currentPosition ?: 0
}
