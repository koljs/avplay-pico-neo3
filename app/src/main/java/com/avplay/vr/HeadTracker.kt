package com.avplay.vr

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * 回退模式的头部姿态跟踪：陀螺仪 + 加速度计互补滤波，输出四元数给 native。
 *
 * 说明：Pico Neo 3 上若 OpenXR runtime 可用，native 直接走 XR 姿态，本类不参与；
 * 它存在是为了在没有 runtime 的环境（开发机、模拟器、无 6DoF 设备）里也能看到
 * 完整立体场景，而不是黑屏。
 */
object HeadTracker : SensorEventListener {

    private var manager: SensorManager? = null
    private var gyro: Sensor? = null
    private var accel: Sensor? = null
    private var running = false

    // 姿态四元数
    private var qw = 1.0f
    private var qx = 0.0f
    private var qy = 0.0f
    private var qz = 0.0f

    private var lastGyroTs = 0L
    private var gyroBias = FloatArray(3)
    private var biasSamples = 0
    private val gyroBuf = FloatArray(3)
    private var gravityLow = FloatArray(3)
    private var lpInit = false

    fun start(context: Context) {
        if (running) return
        val m = context.getSystemService(Context.SENSOR_SERVICE) as SensorManager
        manager = m
        gyro = m.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
        accel = m.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
        gyro?.let { m.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) }
        accel?.let { m.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) }
        running = true
    }

    fun stop() {
        manager?.unregisterListener(this)
        running = false
    }

    fun reset() {
        qw = 1.0f; qx = 0.0f; qy = 0.0f; qz = 0.0f
    }

    override fun onSensorChanged(event: SensorEvent) {
        when (event.sensor.type) {
            Sensor.TYPE_GYROSCOPE -> onGyro(event)
            Sensor.TYPE_ACCELEROMETER -> onAccel(event)
        }
    }

    private fun onGyro(e: SensorEvent) {
        // 静态偏置估计：前 200 帧采样（设备基本静止）
        if (biasSamples < 200) {
            gyroBias[0] += e.values[0]; gyroBias[1] += e.values[1]; gyroBias[2] += e.values[2]
            biasSamples++
            if (biasSamples == 200) {
                gyroBias[0] /= 200f; gyroBias[1] /= 200f; gyroBias[2] /= 200f
            }
            return
        }
        val dt = if (lastGyroTs == 0L) 0.011f else (e.timestamp - lastGyroTs) / 1e9f
        lastGyroTs = e.timestamp
        if (dt <= 0f || dt > 0.1f) return

        gyroBuf[0] = e.values[0] - gyroBias[0]
        gyroBuf[1] = e.values[1] - gyroBias[1]
        gyroBuf[2] = e.values[2] - gyroBias[2]
        integrate(gyroBuf, dt)
        NativeBridge.nativeSetHeadQuat(qx, qy, qz, qw)
    }

    private fun onAccel(e: SensorEvent) {
        // 重力方向低通，用来慢速校正 roll/pitch 漂移
        val a = e.values
        val n = sqrt((a[0] * a[0] + a[1] * a[1] + a[2] * a[2]).toDouble()).toFloat()
        if (n < 0.1f) return
        val gx = a[0] / n; val gy = a[1] / n; val gz = a[2] / n
        if (!lpInit) {
            gravityLow[0] = gx; gravityLow[1] = gy; gravityLow[2] = gz; lpInit = true
        } else {
            val k = 0.04f
            gravityLow[0] += (gx - gravityLow[0]) * k
            gravityLow[1] += (gy - gravityLow[1]) * k
            gravityLow[2] += (gz - gravityLow[2]) * k
        }
    }

    /** 角速度 -> 四元数增量（右手系，角速度单位 rad/s） */
    private fun integrate(w: FloatArray, dt: Float) {
        val ax = w[0] * dt * 0.5f
        val ay = w[1] * dt * 0.5f
        val az = w[2] * dt * 0.5f
        val dq = floatArrayOf(
            -qx * ax - qy * ay - qz * az,
            qw * ax + qy * az - qz * ay,
            qw * ay - qx * az + qz * ax,
            qw * az + qx * ay - qy * ax
        )
        var nw = qw + dq[0]
        var nx = qx + dq[1]
        var ny = qy + dq[2]
        var nz = qz + dq[3]
        val len = sqrt((nw * nw + nx * nx + ny * ny + nz * nz).toDouble()).toFloat()
        if (len < 1e-6f) return
        qw = nw / len; qx = nx / len; qy = ny / len; qz = nz / len
        // 慢速向重力方向回拉（避免长时间漂移）
        if (lpInit) {
            val g = gravityLow
            // 由当前四元数预测机体坐标下的重力
            val px = 2f * (qx * qz - qw * qy)
            val py = 2f * (qy * qz + qw * qx)
            val pz = 1f - 2f * (qx * qx + qy * qy)
            val ex = -(py * g[2] - pz * g[1]) * 0.02f
            val ey = -(pz * g[0] - px * g[2]) * 0.02f
            val ez = -(px * g[1] - py * g[0]) * 0.02f
            val corr = floatArrayOf(ex, ey, ez)
            if (abs(corr[0]) + abs(corr[1]) + abs(corr[2]) > 0.002f) integrate(corr, 1f / 60f)
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
}
