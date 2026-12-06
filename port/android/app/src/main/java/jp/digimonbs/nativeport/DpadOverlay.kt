package jp.digimonbs.nativeport

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.util.Log
import android.view.MotionEvent
import android.view.View

/**
 * Virtual keypad overlay: WS layout in landscape (Y group = up/down on the
 * left pad half, X group = left/right), A/B on the right, START center.
 * Bits follow wsc_hw.h WSC_BTN_* conventions; 1 = pressed.
 */
class DpadOverlay(context: Context, private val onBits: (Int) -> Unit) : View(context) {

    private val circle = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.argb(70, 255, 255, 255); style = Paint.Style.FILL
    }
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.argb(200, 255, 255, 255); textSize = 34f; textAlign = Paint.Align.CENTER
    }

    // WSC_BTN_* bit assignments (match wsc_hw.h)
    private val UP = 0x1; private val DOWN = 0x2
    private val LEFT = 0x4; private val RIGHT = 0x8
    private val A = 0x100; private val B = 0x200; private val START = 0x400

    private data class Key(val cx: Float, val cy: Float, val r: Float,
                           val bit: Int, val name: String)

    private var keys: List<Key> = emptyList()
    private val pressed = HashMap<Int, Int>()   // pointerId -> bit
    @Volatile private var bits = 0

    override fun onSizeChanged(w: Int, h: Int, ow: Int, oh: Int) {
        Log.i("dbs", "overlay size ${w}x${h}")
        val s = minOf(w, h).toFloat()
        val r = s * 0.09f
        keys = listOf(
            Key(w * 0.10f, h * 0.32f, r, UP,    "▲"),
            Key(w * 0.10f, h * 0.68f, r, DOWN,  "▼"),
            Key(w * 0.035f, h * 0.50f, r, LEFT, "◀"),
            Key(w * 0.165f, h * 0.50f, r, RIGHT,"▶"),
            Key(w * 0.86f, h * 0.38f, r, B,     "B"),
            Key(w * 0.96f, h * 0.62f, r, A,     "A"),
            Key(w * 0.50f, h * 0.94f, r * 0.7f, START, "ST"),
        )
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        if (e.actionMasked == MotionEvent.ACTION_DOWN)
            Log.i("dbs", "touch down (${e.x},${e.y})")
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                for (i in 0 until e.pointerCount)
                    hit(e.getX(i), e.getY(i))?.let { k ->
                        pressed[e.getPointerId(i)] = k.bit
                    }
            }
            MotionEvent.ACTION_MOVE -> {
                pressed.clear()
                for (i in 0 until e.pointerCount)
                    hit(e.getX(i), e.getY(i))?.let { k ->
                        pressed[e.getPointerId(i)] = k.bit
                    }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP ->
                pressed.remove(e.getPointerId(e.actionIndex))
            MotionEvent.ACTION_CANCEL -> pressed.clear()
        }
        var b = 0
        for (v in pressed.values) b = b or v
        if (b != bits) { bits = b; onBits(b) }
        return true
    }

    private fun hit(x: Float, y: Float): Key? =
        keys.firstOrNull { (x - it.cx) * (x - it.cx) + (y - it.cy) * (y - it.cy) <= it.r * it.r }

    override fun onDraw(c: Canvas) {
        for (k in keys) {
            c.drawCircle(k.cx, k.cy, k.r, circle)
            c.drawText(k.name, k.cx, k.cy + 12f, label)
        }
    }

    /** Current bitmask for the native poll. */
    fun currentBits(): Int = bits
}
