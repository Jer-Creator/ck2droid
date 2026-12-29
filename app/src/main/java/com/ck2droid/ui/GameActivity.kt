package com.ck2droid.ui

import android.annotation.SuppressLint
import android.content.Intent
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.ck2droid.native.NativeBridge
import com.ck2droid.store.GameStore
import com.ck2droid.touch.Ck2TouchHandler
import com.ck2droid.touch.TouchOverlayView
import java.io.File

/**
 * Layar game: SurfaceView + overlay touch control.
 * Menjalankan binary `ck2` (Linux x86_64) via Box64 dan menampilkan frame di SurfaceView.
 */
class GameActivity : AppCompatActivity(), SurfaceHolder.Callback {

    private lateinit var surfaceView: SurfaceView
    private lateinit var overlay: TouchOverlayView
    private lateinit var hud: TextView
    private lateinit var store: GameStore
    private lateinit var touchHandler: Ck2TouchHandler

    private var gamePid = -1
    private var running = false
    private val hudHandler = android.os.Handler(android.os.Looper.getMainLooper())
    private val hudUpdater = object : Runnable {
        override fun run() {
            updateHud()
            if (running) hudHandler.postDelayed(this, 1000)
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        hideSystemUi()

        store = GameStore(applicationContext)
        val cfg = store.loadConfig()
        val install = store.loadInstallation()

        if (install == null || !File(install.executablePath).exists()) {
            toast("Instalasi CK2 tidak ditemukan")
            finish(); return
        }

        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)

        overlay = TouchOverlayView(this)

        hud = TextView(this).apply {
            setTextColor(0xFFFFFFFF.toInt())
            setShadowLayer(4f, 2f, 2f, 0xFF000000.toInt())
            textSize = 11f
            setPadding(16, 16, 16, 16)
        }

        val root = FrameLayout(this)
        root.addView(surfaceView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        root.addView(overlay, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        root.addView(hud, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT))
        setContentView(root)

        touchHandler = Ck2TouchHandler(1, 1).apply {
            setProfile(store.loadTouchProfile())
        }

        overlay.onTouchListener = { ev -> touchHandler.onTouch(ev) }

        // Konfigurasi Box64 & SDL sebelum launch
        NativeBridge.setBox64Env(GameStore.envJson(cfg.box64Preset))
        NativeBridge.initSDL2(1280, 720)

        startCk2(cfg, install.executablePath, install.gamePath)
    }

    private fun startCk2(cfg: com.ck2droid.model.Ck2Config, exe: String, workDir: String) {
        val renderer = when (cfg.renderer) {
            com.ck2droid.model.Renderer.GL4ES -> NativeBridge.RENDERER_GL4ES
            com.ck2droid.model.Renderer.ZINK -> NativeBridge.RENDERER_ZINK
        }
        gamePid = NativeBridge.launchCk2(
            executablePath = exe,
            workingDir = workDir,
            renderer = renderer,
            resolution = cfg.resolution,
            fullscreen = cfg.fullscreen,
            extraArgs = cfg.extraArgs,
            envJson = GameStore.envJson(cfg.box64Preset)
        )
        running = gamePid > 0
        if (!running) {
            toast("Gagal menjalankan CK2: ${NativeBridge.lastErrorMessage}")
        } else {
            // Jalankan service foreground supaya game tidak dibunuh OS
            startForegroundService(Intent(this, com.ck2droid.service.GameRuntimeService::class.java)
                .putExtra("pid", gamePid))
            hudHandler.post(hudUpdater)
        }
        overlay.setButtons(store.loadTouchProfile().buttons)
        overlay.visibility = View.VISIBLE
    }

    private fun updateHud() {
        val fps = NativeBridge.readFpsFromSharedMemory()
        val mem = if (gamePid > 0) NativeBridge.readMemoryUsageMb(gamePid) else 0
        val sceneName = if (NativeBridge.getCurrentScene() == 1) "GAME" else "MENU"
        hud.text = "$fps FPS  |  ${mem}MB  |  $sceneName  |  PID $gamePid"
        if (!NativeBridge.isCk2Running(gamePid)) stopAndExit()
    }

    // ─── Surface ───

    override fun surfaceCreated(holder: SurfaceHolder) {
        NativeBridge.attachSurface(holder.surface)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, w: Int, h: Int) {
        NativeBridge.setResolution(w, h)
        touchHandler.setScreenSize(w, h)
        overlay.setScreenSize(w, h)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        NativeBridge.detachSurface()
    }

    // ─── Input fisik (keyboard eksternal, mouse BT) ───

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        NativeBridge.sendKeyEvent(mapAndroidKey(keyCode), true)
        return true
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        NativeBridge.sendKeyEvent(mapAndroidKey(keyCode), false)
        return true
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (event.source and android.view.InputDevice.SOURCE_MOUSE ==
            android.view.InputDevice.SOURCE_MOUSE) {
            // Scroll wheel
            if (event.action == MotionEvent.ACTION_SCROLL) {
                val v = event.getAxisValue(MotionEvent.AXIS_VSCROLL)
                NativeBridge.sendScrollEvent((v * 120).toInt())
                return true
            }
        }
        return super.onGenericMotionEvent(event)
    }

    private fun mapAndroidKey(k: Int): Int = k  // CK2 vkey ≈ Android keycode untuk huruf

    // ─── Lifecycle ───

    override fun onPause() {
        super.onPause()
        // Jangan stop game, biarkan jalan di background
    }

    override fun onDestroy() {
        super.onDestroy()
        hudHandler.removeCallbacks(hudUpdater)
        if (running) NativeBridge.stopCk2(gamePid, force = false)
        NativeBridge.destroySDL2()
    }

    private fun stopAndExit() {
        running = false
        toast("CK2 berhenti")
        finish()
    }

    private fun hideSystemUi() {
        window.decorView.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or View.SYSTEM_UI_FLAG_FULLSCREEN
                or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION)
    }

    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_SHORT).show()
}
