package com.ck2droid.model

/**
 * Status instalasi Crusader Kings II (Linux build x86_64).
 */
data class Ck2Installation(
    val isInstalled: Boolean = false,
    val gamePath: String = "",              // folder berisi binary `ck2`
    val executablePath: String = "",        // .../ck2
    val buildType: String = "",             // "linux-x64" | "windows" | ""
    val dlcCount: Int = 0,
    val hasCommon: Boolean = false,
    val sizeBytes: Long = 0L
)

/**
 * Konfigurasi runtime Box64 + grafis untuk CK2.
 */
data class Ck2Config(
    val deviceProfile: DeviceProfile = DeviceProfile.HELIO,
    val box64Preset: Box64Preset = Box64Preset.CK2_OPTIMIZED,
    val renderer: Renderer = Renderer.GL4ES,
    val resolution: String = "1024x576",
    val fullscreen: Boolean = true,
    val vsync: Boolean = true,
    val fpsLimit: Int = 30,
    val audioEnabled: Boolean = true,
    val enableZink: Boolean = false,
    val extraArgs: String = ""
)

enum class Renderer(val label: String, val id: Int) {
    GL4ES("gl4es (GL 2.1 → GLES)", 0),
    ZINK("Zink (OpenGL via Vulkan)", 1)
}

enum class Box64Preset(val label: String, val envVars: Map<String, String>) {
    DEFAULT("Default", mapOf(
        "BOX64_NOBANNER" to "1"
    )),

    CK2_OPTIMIZED("CK2 Optimized", mapOf(
        "BOX64_NOBANNER" to "1",
        "BOX64_LOG" to "0",
        "BOX64_DYNAREC_BIGBLOCK" to "3",
        "BOX64_DYNAREC_STRONGMEM" to "1",
        "BOX64_DYNAREC_SAFEFLAGS" to "1",
        "BOX64_DYNAREC_FASTNAN" to "1",
        "BOX64_DYNAREC_FASTROUND" to "1",
        "BOX64_DYNAREC_CALLRET" to "1",
        "BOX64_DYNAREC_ALIGNED_ATOMICS" to "1"
    )),

    CK2_COMPATIBILITY("CK2 Compatibility (slow, stabil)", mapOf(
        "BOX64_NOBANNER" to "1",
        "BOX64_DYNAREC_BIGBLOCK" to "0",
        "BOX64_DYNAREC_STRONGMEM" to "2",
        "BOX64_DYNAREC_SAFEFLAGS" to "2",
        "BOX64_DYNAREC_FASTNAN" to "0",
        "BOX64_DYNAREC_CALLRET" to "0"
    ))
}

/**
 * Info runtime saat CK2 sedang berjalan.
 */
data class Ck2RuntimeStatus(
    val isRunning: Boolean = false,
    val pid: Int = -1,
    val fps: Int = 0,
    val memoryMb: Int = 0,
    val scene: Ck2Scene = Ck2Scene.UNKNOWN
)

enum class Ck2Scene { MAIN_MENU, GAME, UNKNOWN }

/**
 * Profil perangkat — G96/Mali (perangkat pengembangan) vs Snapdragon/Adreno.
 */
enum class DeviceProfile(val label: String, val summary: String) {
    SNAPDRAGON("Snapdragon (Adreno)", "1280×720 · FPS 30"),
    HELIO("Helio / MediaTek (Mali)", "1024×576 · FPS 30")
}

/** Konfigurasi awal untuk tiap profil. */
fun defaultConfigFor(profile: DeviceProfile): Ck2Config = when (profile) {
    DeviceProfile.SNAPDRAGON -> Ck2Config(
        deviceProfile = DeviceProfile.SNAPDRAGON,
        resolution = "1280x720",
        fpsLimit = 30
    )
    DeviceProfile.HELIO -> Ck2Config(
        deviceProfile = DeviceProfile.HELIO,
        resolution = "1024x576",
        fpsLimit = 30
    )
}

/** Deteksi otomatis profil dari Build.SOC_MANUFACTURER / Build.HARDWARE. */
fun detectDeviceProfile(): DeviceProfile {
    val soc = if (android.os.Build.VERSION.SDK_INT >= 31)
        android.os.Build.SOC_MANUFACTURER.lowercase() else ""
    val hw = android.os.Build.HARDWARE.lowercase()
    return when {
        soc.contains("qualcomm") || soc.contains("snapdragon") -> DeviceProfile.SNAPDRAGON
        hw.contains("qcom") || hw.contains("kalama") || hw.contains("lahaina") -> DeviceProfile.SNAPDRAGON
        else -> DeviceProfile.HELIO
    }
}