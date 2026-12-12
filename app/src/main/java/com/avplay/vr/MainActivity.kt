package com.avplay.vr

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager

/**
 * 单 Activity 宿主：只负责生命周期、Surface、输入事件。
 * 立体渲染（OpenXR 交换链 / 回退渲染）全部在 native 线程完成。
 */
class MainActivity : Activity(), SurfaceHolder.Callback {

    private lateinit var surfaceView: SurfaceView
    private lateinit var controller: SceneController
    private var started = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        hideSystemBars()

        surfaceView = SurfaceView(this).apply {
            holder.addCallback(this@MainActivity)
            keepScreenOn = true
        }
        setContentView(surfaceView)

        controller = SceneController(this)
        controller.onPickFile = { pickLocalVideo() }
        NativeBridge.eventListener = { text -> controller.onEvent(text) }
        NativeBridge.init(this)
        handleCommand(intent)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemBars()
    }

    private fun hideSystemBars() {
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility =
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or
                View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
        window.attributes.layoutInDisplayCutoutMode =
            WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        NativeBridge.setSurface(holder.surface, holder.surfaceFrame.width(), holder.surfaceFrame.height())
        NativeBridge.start()
        HeadTracker.start(this)
        if (!started) {
            started = true
            controller.start()
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        NativeBridge.setSurface(holder.surface, width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        HeadTracker.stop()
        NativeBridge.stop()
        NativeBridge.setSurface(null, 0, 0)
    }

    override fun onPause() {
        super.onPause()
        NativeBridge.onPause()
    }

    override fun onResume() {
        super.onResume()
        NativeBridge.onResume()
    }

    override fun onDestroy() {
        controller.shutdown()
        super.onDestroy()
    }

    // ---- 无手柄设备（开发机/手机）：触摸与方向键映射成 VR 交互 ----
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.action == MotionEvent.ACTION_UP) NativeBridge.tap()
        return true
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        when (keyCode) {
            KeyEvent.KEYCODE_DPAD_RIGHT -> { controller.setFocus(controller.currentFocus() + 1); return true }
            KeyEvent.KEYCODE_DPAD_LEFT -> { controller.setFocus(controller.currentFocus() - 1); return true }
            KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER -> { NativeBridge.tap(); return true }
            KeyEvent.KEYCODE_MENU -> { controller.cycleFormat(); return true }
            KeyEvent.KEYCODE_BACK -> { NativeBridge.tap(); return true }
        }
        return super.onKeyDown(keyCode, event)
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        handleCommand(intent)
    }

    /** 现场调试：adb shell am start -n com.avplay.vr/.MainActivity --es cmd cycle|back|toggle */
    private fun handleCommand(intent: Intent?) {
        when (intent?.getStringExtra("cmd")) {
            "cycle" -> controller.cycleFormat()
            "back" -> controller.onEvent("button:1")
            "toggle" -> controller.onEvent("toggle")
            "focus+" -> controller.setFocus(controller.currentFocus() + 1)
            "focus-" -> controller.setFocus(controller.currentFocus() - 1)
        }
    }

    private fun pickLocalVideo() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "video/*"
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        @Suppress("DEPRECATION")
        startActivityForResult(intent, REQ_PICK)
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_PICK && resultCode == RESULT_OK) {
            val uri: Uri = data?.data ?: return
            runCatching {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            controller.playLocal(uri)
        }
    }

    companion object {
        private const val REQ_PICK = 1001
    }
}
