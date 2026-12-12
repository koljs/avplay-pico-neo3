package com.avplay.vr

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.SurfaceTexture
import android.util.Log
import android.view.Surface

/**
 * JNI 门面。native 方法签名与 cpp/src/jni_bridge.cpp 一一对应。
 *
 * 事件（native -> Kotlin，[onEvent]）：
 *   select:<index>  卡片被点选
 *   button:<index>  工具栏按钮（0 播放/暂停 1 返回 2 回中 3 格式 4 设置）
 *   toggle          播放区点击（播放/暂停）
 *   tap             无控制器设备的触摸点击
 *   recenter        已回中
 */
object NativeBridge {

    private const val TAG = "AvPlayVR"

    var eventListener: ((String) -> Unit)? = null
    var videoSurfaceListener: ((SurfaceTexture) -> Unit)? = null

    init {
        System.loadLibrary("openxr_loader")
        System.loadLibrary("avplayvr")
    }

    external fun nativeInit(activity: Activity)
    external fun nativeSetSurface(surface: Surface?, width: Int, height: Int)
    external fun nativeStart()
    external fun nativeStop()
    external fun nativeOnPause()
    external fun nativeOnResume()
    external fun nativeSetHeadQuat(x: Float, y: Float, z: Float, w: Float)
    external fun nativeSetScene(scene: String)
    external fun nativeUploadBitmap(bitmap: Bitmap): Int
    external fun nativeReleaseTexture(id: Int)
    external fun nativeStatus(): String
    external fun nativeTap()
    external fun nativeRecenter()

    fun init(activity: Activity) {
        Log.i(TAG, "native init, abi=${android.os.Build.SUPPORTED_ABIS.firstOrNull()}")
        nativeInit(activity)
    }

    fun setSurface(surface: Surface?, width: Int, height: Int) =
        nativeSetSurface(surface, width, height)

    fun start() = nativeStart()
    fun stop() = nativeStop()
    fun onPause() = nativeOnPause()
    fun onResume() = nativeOnResume()
    fun recenter() = nativeRecenter()
    fun tap() = nativeTap()

    @JvmStatic
    fun onEvent(text: String) {
        eventListener?.invoke(text)
    }

    @JvmStatic
    fun onVideoSurface(surfaceTexture: SurfaceTexture) {
        videoSurfaceListener?.invoke(surfaceTexture)
    }
}
