package com.ck2droid.model

/**
 * Profil touch control CK2 (dapat disimpan per-user).
 */
data class Ck2TouchProfile(
    val name: String = "CK2 Default (Landscape)",
    val buttons: List<TouchButton> = defaultCk2Buttons(),
    val gestures: List<TouchGesture> = defaultCk2Gestures(),
    val overlayOpacity: Float = 0.55f,
    val buttonScale: Float = 1.0f,
    val leftHanded: Boolean = false
)

data class TouchButton(
    val id: String,
    val label: String,
    val x: Float,            // 0..1 relatif layar
    val y: Float,
    val width: Float,
    val height: Float,
    val mapping: InputMapping,
    val group: ButtonGroup = ButtonGroup.MAP,
    val color: Long = 0x66000000,
    val visible: Boolean = true
)

enum class ButtonGroup { MAP, MENU, GLOBAL }

data class InputMapping(
    val type: InputType,
    val androidKeyCode: Int = -1,     // KeyEvent.KEYCODE_*
    val mouseButton: Int = -1,        // 0=L, 1=R, 2=M
    val scrollDelta: Int = 0,
    val vkey: Int = -1,               // X11/SDL keycode (keysym) untuk injeksi via SDL
    val holdable: Boolean = false
)

enum class InputType {
    MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE, MOUSE_HOLD_MOVE,
    SCROLL_UP, SCROLL_DOWN,
    KEY_TAP, KEY_HOLD,
    PAUSE_TOGGLE, SPEED_UP, SPEED_DOWN,
    ESCAPE, MENU_OPEN, SAVE_F5
}

data class TouchGesture(
    val type: GestureType,
    val mapping: InputMapping,
    val enabled: Boolean = true,
    val sensitivity: Float = 1.0f
)

enum class GestureType {
    TAP,                    // left click
    LONG_PRESS,             // right click / drag kamera
    DOUBLE_TAP,             // quick save (F5)
    DRAG,                   // left button drag (jarak peta / unit)
    TWO_FINGER_DRAG,        // right-button drag → geser kamera peta
    TWO_FINGER_PINCH,       // zoom (scroll)
    THREE_FINGER_TAP        // buka menu (Esc)
}

/**
 * Default tombol CK2 untuk landscape phone.
 * (Tombol ini overlay di atas game; kontrol peta utama tetap sentuhan langsung.)
 */
fun defaultCk2Buttons(): List<TouchButton> = listOf(
    // ─── KIRI ATAS: waktu & pause ───
    TouchButton("pause", "II", 0.02f, 0.05f, 0.075f, 0.09f,
        InputMapping(InputType.PAUSE_TOGGLE, vkey = 32, holdable = true), ButtonGroup.MENU),   // Space
    TouchButton("speed_up", "+", 0.02f, 0.15f, 0.075f, 0.09f,
        InputMapping(InputType.SPEED_UP, vkey = 43), ButtonGroup.MENU),                         // +
    TouchButton("speed_dn", "−", 0.105f, 0.15f, 0.075f, 0.09f,
        InputMapping(InputType.SPEED_DOWN, vkey = 45), ButtonGroup.MENU),                       // -

    // ─── KANAN ATAS: save & escape ───
    TouchButton("esc", "ESC", 0.90f, 0.05f, 0.085f, 0.09f,
        InputMapping(InputType.ESCAPE, vkey = 65307), ButtonGroup.GLOBAL),                      // X11 Esc
    TouchButton("save", "SAVE", 0.90f, 0.15f, 0.085f, 0.09f,
        InputMapping(InputType.SAVE_F5, vkey = 65474), ButtonGroup.MENU),                       // X11 F5

    // ─── KIRI BAWAH: zoom ───
    TouchButton("zoom_in", "＋", 0.02f, 0.80f, 0.09f, 0.11f,
        InputMapping(InputType.SCROLL_UP, scrollDelta = 120), ButtonGroup.MAP),
    TouchButton("zoom_out", "−", 0.12f, 0.80f, 0.09f, 0.11f,
        InputMapping(InputType.SCROLL_DOWN, scrollDelta = -120), ButtonGroup.MAP),

    // ─── KANAN BAWAH: klik kanan (perintah/konteks) ───
    TouchButton("right_click", "RMB", 0.87f, 0.82f, 0.11f, 0.12f,
        InputMapping(InputType.MOUSE_RIGHT, mouseButton = 1, vkey = 1), ButtonGroup.MAP),
    TouchButton("left_click", "LMB", 0.74f, 0.82f, 0.11f, 0.12f,
        InputMapping(InputType.MOUSE_LEFT, mouseButton = 0, vkey = 1), ButtonGroup.MAP)
)

fun defaultCk2Gestures(): List<TouchGesture> = listOf(
    TouchGesture(GestureType.TAP,
        InputMapping(InputType.MOUSE_LEFT, mouseButton = 0)),
    TouchGesture(GestureType.LONG_PRESS,
        InputMapping(InputType.MOUSE_RIGHT, mouseButton = 1)),
    TouchGesture(GestureType.DOUBLE_TAP,
        InputMapping(InputType.SAVE_F5, vkey = 65474)),
    TouchGesture(GestureType.DRAG,
        InputMapping(InputType.MOUSE_HOLD_MOVE, mouseButton = 0), sensitivity = 1.0f),
    TouchGesture(GestureType.TWO_FINGER_DRAG,
        InputMapping(InputType.MOUSE_HOLD_MOVE, mouseButton = 1), sensitivity = 1.0f),
    TouchGesture(GestureType.TWO_FINGER_PINCH,
        InputMapping(InputType.SCROLL_UP), sensitivity = 2.0f),
    TouchGesture(GestureType.THREE_FINGER_TAP,
        InputMapping(InputType.ESCAPE, vkey = 65307))
)