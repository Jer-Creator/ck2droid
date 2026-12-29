package com.ck2droid.native

import android.content.res.AssetManager
import java.io.File

/**
 * M3.1 — memasang "rootfs" guest x86_64 (glibc ABI) dari `assets/rootfs/lib` ke
 * `filesDir/rootfs/lib`.
 *
 * Isi: libc6/libstdc++/libgcc_s + klien X11 + GL/GLU + audio (lihat
 * scripts/fetch-guest-libs.py). Box64 memakainya lewat BOX64_LD_LIBRARY_PATH
 * sehingga binary Linux glibc (ck2) bisa dimuat di Android.
 */
object RootfsInstaller {

    private const val ASSET_DIR = "rootfs/lib"
    private const val MARKER = ".installed"

    /** Pastikan rootfs terpasang; kembalikan direktori lib-nya (atau null bila asset kosong). */
    @Synchronized
    fun ensure(assets: AssetManager, filesDir: File): File? {
        val outDir = File(filesDir, "rootfs/lib")
        val names = try {
            assets.list(ASSET_DIR) ?: emptyArray()
        } catch (t: Throwable) {
            emptyArray()
        }
        if (names.isEmpty()) return null

        val stamp = names.size.toString() + ":" + names.sorted().joinToString(",")
        val marker = File(outDir, MARKER)
        if (marker.exists() && marker.readText() == stamp && names.all { File(outDir, it).exists() }) {
            return outDir
        }

        outDir.mkdirs()
        names.forEach { name ->
            val dst = File(outDir, name)
            assets.open("$ASSET_DIR/$name").use { inp ->
                dst.outputStream().use { inp.copyTo(it) }
            }
            dst.setReadable(true, false)
        }
        marker.writeText(stamp)
        return outDir
    }

    /** Berapa banyak berkas .so yang terpasang. */
    fun count(libDir: File?): Int =
        libDir?.listFiles()?.count { it.name.contains(".so") } ?: 0
}
