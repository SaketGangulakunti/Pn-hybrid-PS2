// SPDX-License-Identifier: GPL-3.0-or-later
package com.pnhybrid.app

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.View

/**
 * On-screen virtual gamepad: D-pad (left), four face buttons (right),
 * two analog sticks (bottom corners) with full multitouch tracking.
 *
 * PS2 controller bit layout used across the project:
 *   bit0 SELECT bit1 L3 bit2 R3 bit3 START
 *   bit4 UP    bit5 RIGHT bit6 DOWN bit7 LEFT
 *   bit8 L2    bit9 R2  bit10 L1 bit11 R1
 *   bit12 TRIANGLE bit13 CIRCLE bit14 CROSS bit15 SQUARE
 */
class TouchControlsView @JvmOverloads constructor(
    context: Context, attrs: AttributeSet? = null
) : View(context, attrs) {

    var onInput: ((bits: Int, lx: Float, ly: Float, rx: Float, ry: Float) -> Unit)? = null

    // control regions
    private data class Region(val cx: Float, val cy: Float, val r: Float)
    private var dpad = Region(0f, 0f, 0f)
    private var face = Region(0f, 0f, 0f)
    private var stickL = Region(0f, 0f, 0f)
    private var stickR = Region(0f, 0f, 0f)

    // touch state
    private val touches = HashMap<Int, Int>()   // pointerId -> regionId
    private var dpadBits = 0
    private var faceBits = 0
    private var lx = 0f; private var ly = 0f
    private var rx = 0f; private var ry = 0f

    private val paintFill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val paintStroke = Paint(Paint.ANTI_ALIAS_FLAG)
    private val paintLabel = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        // density-scaled so labels stay readable on modern phones (the old
        // fixed 28px was ~9dp - nearly invisible on high-density screens)
        textSize = 30f * resources.displayMetrics.density
        textAlign = Paint.Align.CENTER
        setShadowLayer(4f, 1f, 1f, 0xFF000000.toInt())
    }

    private val REGION_DPAD = 0
    private val REGION_FACE = 1
    private val REGION_STICK_L = 2
    private val REGION_STICK_R = 3

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        val m = h * 0.22f
        dpad = Region(m + h * 0.10f, h - m, h * 0.16f)
        face = Region(w - m - h * 0.10f, h - m, h * 0.16f)
        stickL = Region(w * 0.30f, h - h * 0.10f, h * 0.085f)
        stickR = Region(w * 0.70f, h - h * 0.10f, h * 0.085f)
    }

    override fun onDraw(canvas: Canvas) {
        val h = height.toFloat()
        // dim strip along the bottom so controls are readable everywhere
        paintFill.color = 0x33000000
        canvas.drawRect(0f, h * 0.55f, width.toFloat(), h, paintFill)

        // D-pad cross
        paintFill.color = 0x88202020
        paintStroke.color = Color.WHITE
        paintStroke.style = Paint.Style.STROKE
        paintStroke.strokeWidth = 3f
        val d = dpad.r * 0.45f
        canvas.drawRoundRect(dpad.cx - d, dpad.cy - dpad.r, dpad.cx + d, dpad.cy + dpad.r,
                              8f, 8f, paintFill)
        canvas.drawRoundRect(dpad.cx - dpad.r, dpad.cy - d, dpad.cx + dpad.r, dpad.cy + d,
                              8f, 8f, paintFill)
        drawLabel(canvas, "D-PAD", dpad.cx, dpad.cy - dpad.r - 14f)

        // face buttons (diamond)
        val fb = dpad.r * 0.42f
        val fx = face.cx; val fy = face.cy
        val positions = listOf(
            Triple(fx, fy - dpad.r * 0.62f, "△"),   // triangle
            Triple(fx + dpad.r * 0.62f, fy, "○"),   // circle
            Triple(fx, fy + dpad.r * 0.62f, "✕"),   // cross
            Triple(fx - dpad.r * 0.62f, fy, "□")    // square
        )
        for ((i, p) in positions.withIndex()) {
            val bit = when (i) { 0 -> 1 shl 12; 1 -> 1 shl 13
                                 2 -> 1 shl 14; else -> 1 shl 15 }
            val pressed = faceBits and bit != 0
            paintFill.color = if (pressed) 0xAAFF8855 else 0x88404040
            canvas.drawCircle(p.first, p.second, fb, paintFill)
            paintLabel.color = Color.WHITE
            canvas.drawText(p.third, p.first, p.second + 10f, paintLabel)
        }

        // analog sticks
        drawStick(canvas, stickL, lx, ly, "L3")
        drawStick(canvas, stickR, rx, ry, "R3")
    }

    private fun drawLabel(c: Canvas, text: String, x: Float, y: Float) {
        paintLabel.color = 0xAAFFFFFF.toInt()
        c.drawText(text, x, y, paintLabel)
    }

    private fun drawStick(c: Canvas, s: Region, ax: Float, ay: Float, label: String) {
        paintFill.shader = RadialGradient(
            s.cx, s.cy, s.r * 1.4f, 0x88505050.toInt(), 0x22000000,
            Shader.TileMode.CLAMP)
        c.drawCircle(s.cx, s.cy, s.r * 1.2f, paintFill)
        paintFill.shader = null
        paintFill.color = 0xAA909090.toInt()
        c.drawCircle(s.cx + ax * s.r, s.cy + ay * s.r, s.r * 0.55f, paintFill)
        drawLabel(c, label, s.cx, s.cy + s.r * 1.7f)
    }

    private fun regionAt(x: Float, y: Float): Int {
        fun near(r: Region) = (x - r.cx) * (x - r.cx) + (y - r.cy) * (y - r.cy) <=
                              (r.r * 1.6f) * (r.r * 1.6f)
        return when {
            near(dpad) -> REGION_DPAD
            near(face) -> REGION_FACE
            near(stickL) -> REGION_STICK_L
            near(stickR) -> REGION_STICK_R
            else -> -1
        }
    }

    private fun axis(v: Float, r: Float): Float = (v / r).coerceIn(-1f, 1f)

    private fun emit() {
        onInput?.invoke(dpadBits or faceBits, lx, ly, rx, ry)
    }

    override fun onTouchEvent(ev: MotionEvent): Boolean {
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val i = ev.actionIndex
                val reg = regionAt(ev.getX(i), ev.getY(i))
                if (reg >= 0) touches[ev.getPointerId(i)] = reg
                applyTouches(ev)
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                applyTouches(ev)
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP,
            MotionEvent.ACTION_CANCEL -> {
                touches.remove(ev.getPointerId(ev.actionIndex))
                applyTouches(ev)
                return true
            }
        }
        return super.onTouchEvent(ev)
    }

    private fun applyTouches(ev: MotionEvent) {
        dpadBits = 0; faceBits = 0
        lx = 0f; ly = 0f; rx = 0f; ry = 0f
        for ((_, reg) in touches) {
            when (reg) {
                REGION_DPAD -> {
                    val x = axisFor(ev, reg) ?: continue
                    val dx = x.first; val dy = x.second
                    val dead = 0.30f
                    if (dy < -dead) dpadBits = dpadBits or (1 shl 4)     // UP
                    if (dx > dead) dpadBits = dpadBits or (1 shl 5)      // RIGHT
                    if (dy > dead) dpadBits = dpadBits or (1 shl 6)      // DOWN
                    if (dx < -dead) dpadBits = dpadBits or (1 shl 7)     // LEFT
                }
                REGION_FACE -> {
                    val x = axisFor(ev, reg) ?: continue
                    val dx = x.first; val dy = x.second
                    val reach = dpad.r
                    val tx = dx * reach; val ty = dy * reach
                    val r = dpad.r * 0.62f
                    faceBits = when {
                        ty < -r * 0.5 && kotlin.math.abs(tx) < r -> faceBits or (1 shl 12)
                        tx > r * 0.5 && kotlin.math.abs(ty) < r -> faceBits or (1 shl 13)
                        ty > r * 0.5 && kotlin.math.abs(tx) < r -> faceBits or (1 shl 14)
                        tx < -r * 0.5 && kotlin.math.abs(ty) < r -> faceBits or (1 shl 15)
                        else -> faceBits
                    }
                }
                REGION_STICK_L -> {
                    val x = axisFor(ev, reg) ?: continue
                    lx = x.first; ly = x.second
                }
                REGION_STICK_R -> {
                    val x = axisFor(ev, reg) ?: continue
                    rx = x.first; ry = x.second
                }
            }
        }
        emit()
        invalidate()
    }

    /** returns normalized (dx, dy) of the touch currently in the region */
    private fun axisFor(ev: MotionEvent, reg: Int): Pair<Float, Float>? {
        for ((pid, r) in touches) {
            if (r == reg) {
                val i = ev.findPointerIndex(pid)
                if (i >= 0) {
                    val center = when (reg) {
                        REGION_DPAD -> dpad; REGION_FACE -> face
                        REGION_STICK_L -> stickL; else -> stickR
                    }
                    return Pair(axis(ev.getX(i) - center.cx, center.r),
                                axis(ev.getY(i) - center.cy, center.r))
                }
            }
        }
        return null
    }
}
