package com.ck2droid.ui

import android.os.Bundle
import android.view.View
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.CheckBox
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.ck2droid.R
import com.ck2droid.model.*
import com.ck2droid.native.NativeBridge
import com.ck2droid.store.GameStore

/**
 * Layar pengaturan: profil perangkat, renderer, resolusi, preset Box64, FPS.
 */
class SettingsActivity : AppCompatActivity() {

    private lateinit var store: GameStore

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        store = GameStore(applicationContext)
        val cfg = store.loadConfig()
        setContentView(R.layout.activity_settings)

        val profileSpinner = findViewById<Spinner>(R.id.spinnerProfile)
        val rendererSpinner = findViewById<Spinner>(R.id.spinnerRenderer)
        val presetSpinner = findViewById<Spinner>(R.id.spinnerPreset)
        val resSpinner = findViewById<Spinner>(R.id.spinnerResolution)
        val fpsSpinner = findViewById<Spinner>(R.id.spinnerFps)
        val cbVsync = findViewById<CheckBox>(R.id.cbVsync)
        val cbAudio = findViewById<CheckBox>(R.id.cbAudio)
        val cbZink = findViewById<CheckBox>(R.id.cbZink)
        val btnSave = findViewById<android.widget.Button>(R.id.btnSave)
        val tvVersion = findViewById<TextView>(R.id.tvNativeVersion)

        val profiles = DeviceProfile.values()
        profileSpinner.adapter = ArrayAdapter(this, R.layout.item_spinner, profiles.map { it.label })
        profileSpinner.setSelection(profiles.indexOf(cfg.deviceProfile).coerceAtLeast(0))

        val renderers = Renderer.values()
        rendererSpinner.adapter = ArrayAdapter(this, R.layout.item_spinner, renderers.map { it.label })
        rendererSpinner.setSelection(renderers.indexOf(cfg.renderer).coerceAtLeast(0))

        val presets = Box64Preset.values()
        presetSpinner.adapter = ArrayAdapter(this, R.layout.item_spinner, presets.map { it.label })
        presetSpinner.setSelection(presets.indexOf(cfg.box64Preset).coerceAtLeast(0))

        val resolutions = listOf("800x600", "960x540", "1024x576", "1280x720", "1600x900")
        resSpinner.adapter = ArrayAdapter(this, R.layout.item_spinner, resolutions)
        resSpinner.setSelection(resolutions.indexOf(cfg.resolution).coerceAtLeast(2))

        val fpsOpts = listOf(24, 30, 45, 60)
        fpsSpinner.adapter = ArrayAdapter(this, R.layout.item_spinner, fpsOpts.map { "$it FPS" })
        fpsSpinner.setSelection(fpsOpts.indexOf(cfg.fpsLimit).coerceAtLeast(1))

        cbVsync.isChecked = cfg.vsync
        cbAudio.isChecked = cfg.audioEnabled
        cbZink.isChecked = cfg.renderer == Renderer.ZINK
        cbZink.setOnCheckedChangeListener { _, checked ->
            rendererSpinner.setSelection(renderers.indexOf(if (checked) Renderer.ZINK else Renderer.GL4ES).coerceAtLeast(0))
        }

        var lastProfile = cfg.deviceProfile
        profileSpinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                val p = profiles[pos]
                if (p == lastProfile) return
                lastProfile = p
                val d = defaultConfigFor(p)
                rendererSpinner.setSelection(renderers.indexOf(d.renderer).coerceAtLeast(0))
                resSpinner.setSelection(resolutions.indexOf(d.resolution).coerceAtLeast(0))
                fpsSpinner.setSelection(fpsOpts.indexOf(d.fpsLimit).coerceAtLeast(0))
                cbZink.isChecked = d.renderer == Renderer.ZINK
            }
            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }

        val pkg = packageManager.getPackageInfo(packageName, 0)
        tvVersion.text = buildString {
            appendLine("CK2Droid v${pkg.versionName} (build ${if (android.os.Build.VERSION.SDK_INT >= 28) pkg.longVersionCode else pkg.versionCode.toLong()})")
            append("Box64: " + if (NativeBridge.box64Loaded) NativeBridge.getBox64Version() else "belum ditanam / gagal exec")
        }

        btnSave.setOnClickListener {
            val renderer = renderers[rendererSpinner.selectedItemPosition]
            val newCfg = cfg.copy(
                deviceProfile = profiles[profileSpinner.selectedItemPosition],
                renderer = renderer,
                box64Preset = presets[presetSpinner.selectedItemPosition],
                resolution = resolutions[resSpinner.selectedItemPosition],
                fpsLimit = fpsOpts[fpsSpinner.selectedItemPosition],
                vsync = cbVsync.isChecked,
                audioEnabled = cbAudio.isChecked,
                enableZink = renderer == Renderer.ZINK
            )
            store.saveConfig(newCfg)
            NativeBridge.setBox64Env(GameStore.envJson(newCfg.box64Preset))
            Toast.makeText(this, "Pengaturan disimpan", Toast.LENGTH_SHORT).show()
            finish()
        }
    }
}