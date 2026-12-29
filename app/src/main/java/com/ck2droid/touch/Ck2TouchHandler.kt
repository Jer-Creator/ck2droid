package com.ck2droid.touch

import android.view.MotionEvent
import com.ck2droid.model.Ck2TouchProfile
import com.ck2droid.model.InputType
import com.ck2droid.model.TouchButton
import com.ck2droid.native.NativeBridge
import kotlin.math.abs
import kotlin.math.hypot

/**
 * Menerjemahkan sentuhan Android menjadi input mouse/keyboard untuk CK2.
 *
 * Pemetaan dasar (lihat TouchModels.defaultCk2Gestures()):
 *  • tap                 → klik kiri
 *  • tahan ≥ 350 ms      → klik kanan
 *  • drag 1 jari         → tahan kiri + geser (seleksi kotak, drag unit)
 *  • drag 2 jari         → tahan kanan + geser (geser kamera peta)
 *  • pinch 2 jari        → scroll (zoom)
 *  • tombol overlay      → aksi sesuai mapping
 *
 * Catatan M1: panggilan NativeBridge di sini adalah kontrak untuk M3/M6;
 * selama runtime grafis belum ditanam, event hanya no-op yang aman.
 */
class Ck2TouchHandler(private var screenW: Int, private var screenH: Int) {

    private var profile: Ck2TouchProfile = Ck2TouchProfile()
    private var downX = 0f
    private var downY = 0f
    private var downT = 0L
    private var lastX = 0f
    private var lastY = 0f
    private var moved = false
    private var mode = Mode.NONE
    private var rightClickHeld = false
    private var lastPinch = 0f
    private var activeButton: TouchButton? = null

    private enum class Mode { NONE, TAP, LEFT_DRAG, TWO_FINGER }

    /** Normalisasi koordinat layar (pixel SurfaceView) → ruang game 0..1. */
    private fun nx(x: Float) = if (screenW > 0) x / screenW else 0f
    private fun ny(y: Float) = if (screenH > 0) y / screenH else 0f

    fun setScreenSize(w: Int, h: Int) { screenW = w; screenH = h }
    fun setProfile(p: Ck2TouchProfile) { profile = p }

    fun onTouch(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> onDown(event.getX(0), event.getY(0))
            MotionEvent.ACTION_POINTER_DOWN -> {
                if (event.pointerCount == 2) {
                    lastPinch = span(event)
                    // dua jari → tahan tombol kanan untuk geser peta
                    endLeftDrag()
                    NativeBridge.sendMouseEvent(NativeBridge.MOUSE_DOWN, nx(lastX), ny(lastY), 1)
                    rightClickHeld = true
                    mode = Mode.TWO_FINGER
                }
            }
            MotionEvent.ACTION_MOVE -> onMove(event)
            MotionEvent.ACTION_POINTER_UP -> { /* tetap TWO_FINGER sampai semua jari lepas */ }
            MotionEvent.ACTION_UP -> onUp(event.getX(0), event.getY(0))
            MotionEvent.ACTION_CANCEL -> cancel()
        }
        return true
    }

    private fun onDown(x: Float, y: Float) {
        downX = x; downY = y; lastX = x; lastY = y
        downT = System.currentTimeMillis()
        moved = false
        mode = Mode.TAP

        val btn = hitButton(nx(x), ny(y))
        if (btn != null) {
            activeButton = btn
            pressButton(btn, true)
            mode = Mode.NONE
            return
        }
        NativeBridge.sendMouseEvent(NativeBridge.MOUSE_MOVE, nx(x), ny(y), 0)
    }

    private fun onMove(e: MotionEvent) {
        val count = e.pointerCount
        if (mode == Mode.TWO_FINGER && count >= 2) {
            val s = span(e)
            if (lastPinch > 0f) {
                val diff = s - lastPinch
                if (abs(diff) > 12f) {
                    NativeBridge.sendScrollEvent(if (diff > 0) 120 else -120)
                    lastPinch = s
                }
            }
            // geser rata-rata dua jari = gerakkan kursor saat tombol kanan ditahan
            val cx = (e.getX(0) + e.getX(1)) / 2f
            val cy = (e.getY(0) + e.getY(1)) / 2f
            NativeBridge.sendMouseEvent(NativeBridge.MOUSE_MOVE, nx(cx), ny(cy), 1)
            lastX = cx; lastY = cy
            return
        }
        if (mode == Mode.NONE) return   // tombol overlay yang memegang kendali

        val x = e.getX(0); val y = e.getY(0)
        val dist = hypot(x - downX, y - downY)
        if (!moved && dist > 22f) {
            moved = true
            val held = System.currentTimeMillis() - downT
            if (held >= LONG_PRESS_MS) {
                // tahan lalu geser = tahan kanan + geser (geser kamera)
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_DOWN, nx(downX), ny(downY), 1)
                rightClickHeld = true
                mode = Mode.LEFT_DRAG
            } else {
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_DOWN, nx(downX), ny(downY), 0)
                mode = Mode.LEFT_DRAG
            }
        }
        if (moved) {
            NativeBridge.sendMouseEvent(NativeBridge.MOUSE_MOVE, nx(x), ny(y), if (rightClickHeld) 1 else 0)
        }
        lastX = x; lastY = y
    }

    private fun onUp(x: Float, y: Float) {
        val btn = activeButton
        activeButton = null
        if (btn != null) { pressButton(btn, false); mode = Mode.NONE; return }

        if (mode == Mode.TWO_FINGER) {
            if (rightClickHeld) NativeBridge.sendMouseEvent(NativeBridge.MOUSE_UP, nx(x), ny(y), 1)
            rightClickHeld = false
            mode = Mode.NONE
            return
        }
        if (mode == Mode.LEFT_DRAG) {
            endLeftDrag()
            mode = Mode.NONE
            return
        }
        if (mode == Mode.TAP) {
            val held = System.currentTimeMillis() - downT
            if (held >= LONG_PRESS_MS) {
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_DOWN, nx(x), ny(y), 1)
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_UP, nx(x), ny(y), 1)
            } else {
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_MOVE, nx(x), ny(y), 0)
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_DOWN, nx(x), ny(y), 0)
                NativeBridge.sendMouseEvent(NativeBridge.MOUSE_UP, nx(x), ny(y), 0)
            }
            mode = Mode.NONE
        }
    }

    private fun endLeftDrag() {
        if (mode == Mode.LEFT_DRAG) {
            val b = if (rightClickHeld) 1 else 0
            NativeBridge.sendMouseEvent(NativeBridge.MOUSE_UP, nx(lastX), ny(lastY), b)
            rightClickHeld = false
        }
    }

    private fun cancel() {
        endLeftDrag()
        rightClickHeld = false
        activeButton?.let { pressButton(it, false) }
        activeButton = null
        mode = Mode.NONE
    }

    private fun pressButton(b: TouchButton, pressed: Boolean) {
        when (b.mapping.type) {
            InputType.MOUSE_LEFT, InputType.MOUSE_RIGHT, InputType.MOUSE_MIDDLE -> {
                val btn = b.mapping.mouseButton.coerceAtLeast(0)
                NativeBridge.sendMouseEvent(if (pressed) NativeBridge.MOUSE_DOWN else NativeBridge.MOUSE_UP, 0.5f, 0.5f, btn)
            }
            InputType.SCROLL_UP -> if (pressed) NativeBridge.sendScrollEvent(120)
            InputType.SCROLL_DOWN -> if (pressed) NativeBridge.sendScrollEvent(-120)
            else -> NativeBridge.sendKeyEvent(b.mapping.vkey, pressed)
        }
    }

    private fun hitButton(rx: Float, ry: Float): TouchButton? =
        profile.buttons.firstOrNull { b ->
            b.visible && rx >= b.x && rx <= b.x + b.width && ry >= b.y && ry <= b.y + b.height
        }

    private fun span(e: MotionEvent): Float =
        hypot(e.getX(0) - e.getX(1), e.getY(0) - e.getY(1))

    companion object {
        private const val LONG_PRESS_MS = 350L
    }
}