package com.ck2droid.store

import android.content.Context
import com.google.gson.Gson
import com.ck2droid.model.*
import java.io.File

/**
 * Menyimpan konfigurasi CK2, instalasi, dan profil touch ke SharedPreferences.
 */
class GameStore(private val ctx: Context) {

    private val prefs = ctx.getSharedPreferences("ck2droid", Context.MODE_PRIVATE)
    private val gson = Gson()

    // ─── Instalasi ───
    fun saveInstallation(i: Ck2Installation) {
        prefs.edit().putString(KEY_INSTALL, gson.toJson(i)).apply()
    }

    fun loadInstallation(): Ck2Installation? =
        prefs.getString(KEY_INSTALL, null)?.let { gson.fromJson(it, Ck2Installation::class.java) }

    // ─── Config ───
    fun saveConfig(c: Ck2Config) {
        prefs.edit().putString(KEY_CONFIG, gson.toJson(c)).apply()
    }

    fun loadConfig(): Ck2Config =
        prefs.getString(KEY_CONFIG, null)?.let { gson.fromJson(it, Ck2Config::class.java) }
            ?: defaultConfigFor(detectDeviceProfile())

    // ─── Touch Profile ───
    fun saveTouchProfile(p: Ck2TouchProfile) {
        prefs.edit().putString(KEY_TOUCH, gson.toJson(p)).apply()
    }

    fun loadTouchProfile(): Ck2TouchProfile =
        prefs.getString(KEY_TOUCH, null)?.let { gson.fromJson(it, Ck2TouchProfile::class.java) }
            ?: Ck2TouchProfile()

    // ─── Info DLC dari folder dlc/ ───
    fun countDlc(gamePath: String): Int {
        val dlc = File(gamePath, "dlc")
        if (!dlc.isDirectory) return 0
        return dlc.listFiles()?.count { f ->
            f.isFile && (f.name.endsWith(".dlc") || f.name.endsWith(".zip"))
        } ?: 0
    }

    companion object {
        private const val KEY_INSTALL = "ck2_installation"
        private const val KEY_CONFIG = "ck2_config"
        private const val KEY_TOUCH = "ck2_touch_profile"

        /** Serialisasi env vars Box64 preset ke JSON untuk native. */
        fun envJson(p: Box64Preset): String = Gson().toJson(p.envVars)
    }
}