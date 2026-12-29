package com.ck2droid.native

/**
 * JNI bridge ke native C++ untuk menjalankan CK2 (Linux x86_64) via Box64.
 *
 * libck2droid.so = JNI bridge (selalu ada di APK).
 * libbox64.so / libSDL2.so = runtime opsional (ditambahkan di M2/M3);
 * bila belum ada, app tetap jalan dan UI tetap berfungsi.
 */
object NativeBridge {

    private var initialized = false

    /** true bila libbox64.so berhasil dimuat — syarat game bisa dijalankan. */
    var box64Loaded: Boolean = false
        private set

    var lastErrorMessage: String = ""
        private set

    @JvmStatic
    fun init(filesDir: String, cacheDir: String, nativeLibDir: String): Boolean {
        if (initialized) return true

        try {
            System.loadLibrary("c++_shared")
            System.loadLibrary("ck2droid")
        } catch (e: UnsatisfiedLinkError) {
            lastErrorMessage = "libck2droid gagal dimuat: ${e.message}"
            android.util.Log.e("NativeBridge", lastErrorMessage)
            return false
        }

        try {
            System.loadLibrary("SDL2")
        } catch (e: UnsatisfiedLinkError) {
            android.util.Log.w("NativeBridge", "SDL2 belum ada (opsional): ${e.message}")
        }

        // box64 adalah executable PIE (bukan shared library), dinamai libbox64.so
        // supaya Android mengekstraknya ke nativeLibraryDir yang boleh di-exec.
        val box64 = java.io.File(nativeLibDir, "libbox64.so")
        if (box64.exists()) {
            setBox64Binary(box64.absolutePath)
            box64Loaded = testBox64()
            if (box64Loaded) {
                android.util.Log.i("NativeBridge", "box64 siap: ${getBox64Version()}")
            } else {
                lastErrorMessage = "libbox64.so ada tapi tidak bisa di-exec: ${box64.absolutePath}"
                android.util.Log.e("NativeBridge", lastErrorMessage)
            }
        } else {
            android.util.Log.w("NativeBridge", "libbox64.so belum ditanam (M2): ${box64.absolutePath}")
        }

        initialized = try {
            nInit(filesDir, cacheDir)
        } catch (t: Throwable) {
            lastErrorMessage = t.message ?: "nInit() gagal"
            false
        }
        return initialized
    }

    fun isInitialized(): Boolean = initialized

    // ─── Environment / Box64 ───
    external fun setBox64Binary(path: String)
    external fun setBox64Env(envJson: String): Boolean
    external fun testBox64(): Boolean
    external fun getBox64Version(): String

    /** Jalankan ELF x86_64 (mis. asset hello) lewat box64; kembali "exit=<kode>\n<output>". */
    external fun runX64(exePath: String, arg1: String): String

    /**
     * M3.1 — uji menjalankan `ck2` asli dengan rootfs glibc guest (tanpa X server).
     * Mengembalikan "exit=<kode>\n<output>" (timeout default 20 dtk).
     */
    external fun runCk2Test(gameDir: String, libDir: String, homeDir: String, timeoutSec: Int): String

    // ─── Game Launch ───
    external fun launchCk2(
        executablePath: String,
        workingDir: String,
        renderer: Int,
        resolution: String,
        fullscreen: Boolean,
        extraArgs: String,
        envJson: String
    ): Int

    external fun stopCk2(pid: Int, force: Boolean): Boolean
    external fun isCk2Running(pid: Int): Boolean
    external fun getCk2Pid(): Int

    // ─── Runtime info ───
    external fun readFpsFromSharedMemory(): Int
    external fun readMemoryUsageMb(pid: Int): Int
    external fun getCurrentScene(): Int
    external fun getLastError(): String

    // ─── Input (SDL2 injection, dipakai penuh di M3+) ───
    external fun initSDL2(width: Int, height: Int): Boolean
    external fun destroySDL2()
    external fun sendTouchEvent(pointerId: Int, action: Int, x: Float, y: Float, pressure: Float): Boolean
    external fun sendKeyEvent(vkey: Int, pressed: Boolean): Boolean
    external fun sendMouseEvent(action: Int, x: Float, y: Float, button: Int): Boolean
    external fun sendScrollEvent(delta: Int): Boolean
    external fun sendAxisEvent(axis: Int, value: Float): Boolean

    // ─── Graphics ───
    external fun attachSurface(surface: android.view.Surface): Boolean
    external fun detachSurface()
    external fun setResolution(width: Int, height: Int): Boolean

    // ─── System ───
    private external fun nInit(filesDir: String, cacheDir: String): Boolean
    external fun shutdown(): Boolean

    // ─── Konstanta ───
    const val TOUCH_DOWN = 0
    const val TOUCH_UP = 1
    const val TOUCH_MOVE = 2
    const val MOUSE_DOWN = 0
    const val MOUSE_UP = 1
    const val MOUSE_MOVE = 2

    const val RENDERER_GL4ES = 0
    const val RENDERER_ZINK = 1
    const val RENDERER_VULKAN = 1   // alias
    const val RENDERER_OPENGL = 1
    const val RENDERER_GLES = 0
}