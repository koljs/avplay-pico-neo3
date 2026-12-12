package com.avplay.vr

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface

/**
 * 所有 2D 文字/图标都先画成位图，再由 native 上传成纹理贴到 3D 面上。
 * 这样界面全部由 GL 渲染，不再依赖任何 Android View / 2D 面板。
 */
object TextBitmap {

    private const val UA = "sans-serif-medium"

    /** 标题条：透明底 + 白字，宽度随文本自适应 */
    fun label(text: String, width: Int = 1024, height: Int = 160): Bitmap {
        val bmp = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = height * 0.56f
            typeface = Typeface.create(UA, Typeface.BOLD)
            textAlign = Paint.Align.CENTER
        }
        c.drawText(text, width / 2f, height * 0.66f, p)
        return bmp
    }

    /** HUD：左上角状态条 */
    fun hud(text: String, width: Int = 1024, height: Int = 128): Bitmap {
        val bmp = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val bg = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.argb(140, 8, 14, 26)
        }
        c.drawRoundRect(RectF(0f, 0f, width.toFloat(), height.toFloat()), 28f, 28f, bg)
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.argb(235, 220, 240, 255)
            textSize = height * 0.44f
            typeface = Typeface.create(UA, Typeface.NORMAL)
        }
        c.drawText(text, 26f, height * 0.64f, p)
        return bmp
    }

    /** 工具栏图标：圆角方块 + 单字/短词 */
    fun button(text: String, size: Int = 256): Bitmap {
        val bmp = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.argb(235, 235, 245, 255)
            textSize = size * 0.36f
            typeface = Typeface.create(UA, Typeface.BOLD)
            textAlign = Paint.Align.CENTER
        }
        c.drawText(text, size / 2f, size * 0.63f, p)
        return bmp
    }

    /** 演示用封面：渐变底 + 大字号标题 */
    fun poster(title: String, index: Int, width: Int = 512, height: Int = 736): Bitmap {
        val bmp = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val top = intArrayOf(0xFF1B2A4A.toInt(), 0xFF3A1F45.toInt(), 0xFF123A3A.toInt(), 0xFF3A2A12.toInt())
        val bottom = intArrayOf(0xFF070B14.toInt(), 0xFF0A0712.toInt(), 0xFF04100F.toInt(), 0xFF100B04.toInt())
        val k = index % top.size
        val shader = LinearGradient(0f, 0f, 0f, height.toFloat(), top[k], bottom[k], Shader.TileMode.CLAMP)
        c.drawRect(RectF(0f, 0f, width.toFloat(), height.toFloat()), Paint().apply { this.shader = shader })

        // 装饰光斑
        val glow = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(60, 120, 200, 255) }
        c.drawCircle(width * 0.72f, height * 0.26f, width * 0.30f, glow)

        val num = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.argb(120, 255, 255, 255)
            textSize = height * 0.30f
            typeface = Typeface.create(UA, Typeface.BOLD)
        }
        c.drawText("%02d".format(index + 1), width * 0.07f, height * 0.34f, num)

        val tp = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = height * 0.085f
            typeface = Typeface.create(UA, Typeface.BOLD)
        }
        wrapText(c, title, tp, width * 0.07f, height * 0.72f, width * 0.86f, height * 0.10f)
        return bmp
    }

    private fun wrapText(c: Canvas, text: String, p: Paint, x: Float, y: Float, maxW: Float, lineH: Float) {
        var line = StringBuilder()
        var cy = y
        for (ch in text) {
            val test = line.toString() + ch
            if (p.measureText(test) > maxW && line.isNotEmpty()) {
                c.drawText(line.toString(), x, cy, p)
                line = StringBuilder().append(ch)
                cy += lineH
                if (cy > y + lineH * 2.2f) return
            } else {
                line.append(ch)
            }
        }
        if (line.isNotEmpty()) c.drawText(line.toString(), x, cy, p)
    }
}
