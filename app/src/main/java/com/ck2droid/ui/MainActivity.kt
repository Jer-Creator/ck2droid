package com.ck2droid.ui

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.provider.DocumentsContract
import android.provider.Settings
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import com.ck2droid.databinding.ActivityMainBinding
import com.ck2droid.model.Ck2Installation
import com.ck2droid.native.NativeBridge
import com.ck2droid.native.RootfsInstaller
import com.ck2droid.store.GameStore
import java.io.File
import java.io.RandomAccessFile

/**
 * Layar utama: deteksi instalasi CK2 (Linux x86_64), konfigurasi, tombol Play.
 */
class MainActivity : AppCompatActivity() {

    private lateinit var binding: ActivityMainBinding
    private lateinit var store: GameStore
    private var detection: Ck2Installation = Ck2Installation()
    private var pendingPickPath: String? = null

    private val pickGameFolder = registerForActivityResult(
        ActivityResultContracts.OpenDocumentTree()
    ) { uri -> uri?.let { onGameFolderPicked(it) } }

    private val notifPermLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { }

    private val allFilesLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) {
        val pending = pendingPickPath
        pendingPickPath = null
        if (hasAllFilesAccess()) {
            if (pending != null) applyPickedFolder(pending) else autoDetect()
        } else {
            toast("Izin 'Akses semua file' belum diberikan")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        binding = ActivityMainBinding.inflate(layoutInflater)
        setContentView(binding.root)

        store = GameStore(applicationContext)

        // Buat folder external app-specific: /sdcard/Android/data/com.ck2droid/files
        // (Android hanya membuatnya saat getExternalFilesDir() dipanggil). Log tes
        // juga dicerminkan ke sini supaya kelihatan di file manager.
        try {
            val ext = getExternalFilesDir(null)
            if (ext != null) {
                File(ext, "logs").mkdirs()
                File(ext, "screenshots").mkdirs()
            }
        } catch (_: Exception) {}

        if (!NativeBridge.init(filesDir.absolutePath, cacheDir.absolutePath, applicationInfo.nativeLibraryDir)) {
            toast("Native layer gagal dimuat: ${NativeBridge.lastErrorMessage}")
        }

        requestNotificationPermission()
        setupUi()
        renderAbout()
    }

    override fun onResume() {
        super.onResume()
        autoDetect()
    }

    /** Versi aplikasi (dari PackageManager) + versi box64. */
    private fun renderAbout() {
        val pkg = packageManager.getPackageInfo(packageName, 0)
        val appVer = "${pkg.versionName} (build ${if (Build.VERSION.SDK_INT >= 28) pkg.longVersionCode else pkg.versionCode.toLong()})"
        val boxVer = if (NativeBridge.box64Loaded) NativeBridge.getBox64Version() else "belum siap"
        binding.tvAbout.text = buildString {
            appendLine("CK2Droid v$appVer")
            appendLine("box64: $boxVer")
            appendLine("CK2Droid tidak menyertakan file game.")
            append("Kamu perlu build Linux CK2 (Steam) yang kamu miliki.")
        }
    }

    private fun setupUi() {
        binding.btnPickFolder.setOnClickListener { pickGameFolder.launch(null) }

        binding.btnPlay.setOnClickListener {
            if (!detection.isInstalled) {
                toast("Pilih folder CK2 terlebih dahulu")
                return@setOnClickListener
            }
            if (!hasAllFilesAccess()) { requestAllFilesAccess(); return@setOnClickListener }
            if (!NativeBridge.box64Loaded) {
                toast("box64 belum siap di perangkat ini — lihat 'Tes box64' di kartu Konfigurasi.")
                return@setOnClickListener
            }
            startActivity(Intent(this, GameActivity::class.java))
        }

        binding.btnSettings.setOnClickListener {
            startActivity(Intent(this, SettingsActivity::class.java))
        }

        binding.btnGamedata.setOnClickListener {
            if (!detection.isInstalled) { toast("Pilih folder CK2 terlebih dahulu"); return@setOnClickListener }
            val dir = File(detection.gamePath)
            toast("Folder game: ${dir.absolutePath}")
        }

        binding.btnVerify.setOnClickListener { verifyInstallation() }

        binding.btnTestBox64.setOnClickListener { runBox64SelfTest() }
        binding.btnTestCk2.setOnClickListener { runCk2SelfTest() }

        binding.tvStatus.setOnClickListener {
            if (!hasAllFilesAccess()) requestAllFilesAccess()
        }
    }

    private fun autoDetect() {
        if (!hasAllFilesAccess()) {
            detection = Ck2Installation()
            binding.tvSubtitle.text = "Izin belum diberikan"
            binding.tvStatus.text = "CK2Droid butuh izin 'Akses semua file' untuk membaca folder game. Ketuk tulisan ini untuk membukanya."
            binding.btnPlay.isEnabled = false
            renderConfig()
            return
        }

        val saved = store.loadInstallation()
        val restored = saved?.takeIf {
            it.isInstalled && it.executablePath.isNotEmpty() && File(it.executablePath).exists()
        }
        if (restored != null) {
            detection = restored
            renderStatus()
            return
        }

        val ext = Environment.getExternalStorageDirectory()
        val candidates = listOf(
            File(ext, "CK2"),
            File(ext, "Games/CK2"),
            File(ext, "Games/Crusader Kings II"),
            File(ext, "Crusader Kings II"),
            File("/sdcard/CK2"),
            File(getExternalFilesDir(null), "ck2")
        )
        val found = candidates.mapNotNull { findCk2(it) }.firstOrNull()
        if (found != null) {
            applyFolder(found.parentFile?.absolutePath ?: found.absolutePath, silent = true)
        } else {
            detection = Ck2Installation()
            binding.tvSubtitle.text = "Belum terpasang"
            binding.tvStatus.text = "CK2 (build Linux x86_64) belum terdeteksi.\nTekan 'Pilih Folder', arahkan ke folder berisi binary `ck2` + `common/` + `gfx/`."
            binding.btnPlay.isEnabled = false
            renderConfig()
        }
    }

    private fun onGameFolderPicked(uri: Uri) {
        val path = resolvePath(uri)
        if (path == null) { toast("Gagal membaca folder yang dipilih"); return }
        if (!hasAllFilesAccess()) {
            pendingPickPath = path
            toast("Beri izin 'Akses semua file' untuk CK2Droid")
            requestAllFilesAccess()
            return
        }
        applyPickedFolder(path)
    }

    private fun applyPickedFolder(path: String) { applyFolder(path, silent = false) }

    private fun applyFolder(path: String, silent: Boolean) {
        val dir = File(path)
        if (!dir.isDirectory) { toast("Folder tidak bisa dibaca: $path"); return }

        val exe = findCk2(dir)
        if (exe == null) {
            val win = findWindowsExe(dir, 0)
            if (win != null) {
                detection = Ck2Installation(
                    isInstalled = false,
                    gamePath = win.parentFile?.absolutePath ?: dir.absolutePath,
                    buildType = "windows"
                )
                binding.tvSubtitle.text = "Versi Windows terdeteksi"
                binding.tvStatus.text = "Ditemukan ${win.name} (build Windows).\nCK2Droid butuh build Linux (binary `ck2` tanpa ekstensi). Unduh lewat Steam di PC: Properties → Betas/Linux, atau salin folder dari instalasi Linux."
                binding.btnPlay.isEnabled = false
                renderConfig()
                return
            }
            val listing = dir.listFiles()?.take(8)?.joinToString(", ") { it.name } ?: "tidak terbaca"
            if (!silent) toast("Binary `ck2` tidak ada di folder ini. Isi: $listing")
            return
        }

        val root = exe.parentFile ?: dir
        val dlc = store.countDlc(root.absolutePath)
        detection = Ck2Installation(
            isInstalled = true,
            gamePath = root.absolutePath,
            executablePath = exe.absolutePath,
            buildType = "linux-x64",
            dlcCount = dlc,
            hasCommon = File(root, "common").isDirectory
        )
        store.saveInstallation(detection)
        renderStatus()
        if (!silent) toast("CK2 terdeteksi${if (dlc > 0) " · $dlc DLC" else ""}")
    }

    /**
     * Cari binary CK2 Linux: `ck2` (ELF x86-64) yang berada di folder yang sama dengan
     * `common/` atau `gfx/`. Telusuri maks 3 level subfolder.
     */
    private fun findCk2(dir: File, depth: Int = 0): File? {
        if (!dir.isDirectory) return null
        for (name in listOf("ck2", "ck2.bin")) {
            val f = File(dir, name)
            if (f.isFile && isElfX64(f) && (File(dir, "common").isDirectory || File(dir, "gfx").isDirectory)) return f
        }
        if (depth >= 3) return null
        for (c in dir.listFiles() ?: return null) {
            if (c.isDirectory && !c.name.startsWith(".")) {
                findCk2(c, depth + 1)?.let { return it }
            }
        }
        return null
    }

    private fun findWindowsExe(dir: File, depth: Int): File? {
        if (!dir.isDirectory) return null
        for (name in listOf("ck2game.exe", "ck2.exe", "CK2Game.exe")) {
            val f = File(dir, name)
            if (f.isFile) return f
        }
        if (depth >= 2) return null
        for (c in dir.listFiles() ?: return null) {
            if (c.isDirectory && !c.name.startsWith(".")) findWindowsExe(c, depth + 1)?.let { return it }
        }
        return null
    }

    private fun isElfX64(f: File): Boolean = try {
        RandomAccessFile(f, "r").use { raf ->
            val b = ByteArray(5)
            if (raf.read(b) < 5) return false
            b[0].toInt() == 0x7F && b[1].toInt() == 'E'.code && b[2].toInt() == 'L'.code && b[3].toInt() == 'F'.code && b[4].toInt() == 2
        }
    } catch (_: Exception) { false }

    private fun verifyInstallation() {
        if (!detection.isInstalled) { toast("Pilih folder CK2 terlebih dahulu"); return }
        val root = File(detection.gamePath)
        val exeOk = File(detection.executablePath).isFile && isElfX64(File(detection.executablePath))
        val required = listOf("common", "history", "map", "gfx", "interface", "localisation")
        val missing = required.filter { !File(root, it).isDirectory }
        val dlc = store.countDlc(root.absolutePath)
        detection = detection.copy(dlcCount = dlc)
        store.saveInstallation(detection)
        renderStatus()

        val totalBytes = root.walkTopDown().filter { it.isFile }.sumOf { it.length() }
        val sizeGb = "%.2f".format(totalBytes / 1_073_741_824.0)
        binding.tvStatus.text = buildString {
            appendLine(if (exeOk && missing.isEmpty()) "✅ Instalasi valid" else "⚠️ Ada yang kurang")
            appendLine("Binary : ${if (exeOk) "ck2 (ELF x86-64) OK" else "TIDAK ditemukan / bukan ELF x64"}")
            appendLine("Folder : ${required.joinToString { if (File(root, it).isDirectory) "✓ $it" else "✗ $it" }}")
            appendLine("DLC    : $dlc")
            appendLine("Ukuran : $sizeGb GB")
            if (missing.isNotEmpty()) append("Hilang : ${missing.joinToString()}")
        }
        toast(if (exeOk && missing.isEmpty()) "Instalasi valid · $dlc DLC · $sizeGb GB" else "File game belum lengkap")
    }

    private fun renderStatus() {
        binding.tvSubtitle.text = "Terpasang · Linux x64" +
            (if (detection.dlcCount > 0) " · ${detection.dlcCount} DLC" else "")
        binding.tvStatus.text = buildString {
            appendLine("✅ Crusader Kings II terdeteksi")
            appendLine("Path  : ${detection.gamePath}")
            appendLine("Binary: ${detection.executablePath}")
            appendLine("DLC   : ${detection.dlcCount}")
        }
        binding.btnPlay.isEnabled = detection.isInstalled
        renderConfig()
    }

    private fun renderConfig() {
        val cfg = store.loadConfig()
        val runtime = if (NativeBridge.box64Loaded) "box64: siap · ${NativeBridge.getBox64Version()}" else "box64: belum ditanam / gagal exec"
        binding.tvConfig.text = buildString {
            appendLine("Profil    : ${cfg.deviceProfile.label}")
            appendLine("Renderer  : ${cfg.renderer.label}")
            appendLine("Resolusi  : ${cfg.resolution}")
            appendLine("Box64     : ${cfg.box64Preset.label}")
            appendLine("Batas FPS : ${cfg.fpsLimit}")
            appendLine("Runtime   : $runtime")
        }
    }

    /** Tree URI SAF ("primary:CK2") → "/storage/emulated/0/CK2". */
    private fun resolvePath(uri: Uri): String? {
        val docId = try { DocumentsContract.getTreeDocumentId(uri) } catch (_: Exception) { null } ?: return null
        val sep = docId.indexOf(':')
        if (sep < 0) return null
        val volume = docId.substring(0, sep)
        val rel = docId.substring(sep + 1)
        val base = when {
            volume.equals("primary", ignoreCase = true) || volume.equals("home", ignoreCase = true) ->
                Environment.getExternalStorageDirectory().absolutePath
            else -> "/storage/$volume"
        }
        return if (rel.isEmpty()) base else "$base/$rel"
    }

    private fun hasAllFilesAccess(): Boolean =
        Build.VERSION.SDK_INT < Build.VERSION_CODES.R || Environment.isExternalStorageManager()

    private fun requestAllFilesAccess() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        try {
            allFilesLauncher.launch(
                Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION).apply {
                    data = Uri.parse("package:$packageName")
                }
            )
        } catch (_: Exception) {
            try {
                allFilesLauncher.launch(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
            } catch (_: Exception) {
                toast("Buka Pengaturan → Aplikasi → CK2Droid → Izin → Akses semua file")
            }
        }
    }

    private fun requestNotificationPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
                notifPermLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }
    }

    /**
     * Uji M2: salin hello x86_64 dari assets ke filesDir lalu jalankan lewat box64.
     * Hasil (exit code + output) ditampilkan di dialog.
     */
    private fun runBox64SelfTest() {
        binding.btnTestBox64.isEnabled = false
        binding.btnTestBox64.text = "Menjalankan tes…"
        Thread {
            val sb = StringBuilder()
            sb.appendLine("box64Loaded = ${NativeBridge.box64Loaded}")
            sb.appendLine("versi      = ${NativeBridge.getBox64Version()}")
            var result = "ERROR: asset x64test/hello tidak ditemukan di APK"
            try {
                val dir = File(filesDir, "x64test")
                dir.mkdirs()
                val out = File(dir, "hello")
                if (out.exists()) out.delete()
                assets.open("x64test/hello").use { inp ->
                    out.outputStream().use { inp.copyTo(it) }
                }
                out.setExecutable(true, false)
                sb.appendLine("binary     = ${out.absolutePath} (${out.length()} byte)")
                result = NativeBridge.runX64(out.absolutePath, "")
            } catch (t: Throwable) {
                result = "ERROR: ${t.javaClass.simpleName}: ${t.message}"
            }
            runOnUiThread {
                binding.btnTestBox64.isEnabled = true
                binding.btnTestBox64.text = "Tes box64 (hello x86_64)"
                renderAbout()
                showLogDialog("Tes box64", sb.toString(), result, "box64-test.log")
            }
        }.start()
    }

    /**
     * Uji M3.1: pasang rootfs glibc x86_64 lalu jalankan `ck2` asli lewat box64
     * (belum ada X server → diharapkan berhenti di "tidak bisa buka display",
     * yang membuktikan seluruh stack glibc/X11/GL guest berhasil dimuat).
     */
    private fun runCk2SelfTest() {
        if (!detection.isInstalled) { toast("Pilih folder CK2 terlebih dahulu"); return }
        binding.btnTestCk2.isEnabled = false
        binding.btnTestCk2.text = "Menjalankan ck2…"
        Thread {
            val sb = StringBuilder()
            sb.appendLine("box64 = ${NativeBridge.getBox64Version()}")
            sb.appendLine("folder = ${detection.gamePath}")
            var result: String
            try {
                val libDir = RootfsInstaller.ensure(assets, filesDir)
                if (libDir == null) {
                    result = "ERROR: assets/rootfs/lib kosong di APK (CI belum menjalankan fetch-guest-libs.py)"
                } else {
                    sb.appendLine("rootfs = ${libDir.absolutePath} (${RootfsInstaller.count(libDir)} lib)")
                    val home = File(filesDir, "home").apply { mkdirs() }
                    File(home, "tmp").mkdirs()
                    result = NativeBridge.runCk2Test(detection.gamePath, libDir.absolutePath, home.absolutePath, 120)
                    result += dumpUserDir(home)
                }
            } catch (t: Throwable) {
                result = "ERROR: ${t.javaClass.simpleName}: ${t.message}"
            }
            runOnUiThread {
                binding.btnTestCk2.isEnabled = true
                binding.btnTestCk2.text = "Tes ck2 (rootfs glibc)"
                showLogDialog("Tes ck2 (glibc, tanpa layar)", sb.toString(), result, "ck2-test.log")
            }
        }.start()
    }

    /**
     * Dump isi folder user game (~/.paradoxinteractive) setelah tes: daftar berkas +
     * isi berkas teks kecil (log/settings) — untuk melihat apa yang ditulis game.
     */
    private fun dumpUserDir(home: File): String {
        val root = File(home, ".paradoxinteractive")
        if (!root.exists()) return "\n[userdir] tidak ada: ${root.absolutePath}\n"
        val sb = StringBuilder("\n[userdir] ${root.absolutePath}\n")
        var count = 0
        fun walk(f: File, depth: Int) {
            if (count > 80) return
            val kids = f.listFiles() ?: return
            for (k in kids.sortedBy { it.name }) {
                count++
                val rel = k.absolutePath.removePrefix(root.parentFile!!.absolutePath)
                if (k.isDirectory) {
                    sb.append("  ".repeat(depth)).append("D ").append(rel).append("\n")
                    walk(k, depth + 1)
                } else {
                    sb.append("  ".repeat(depth)).append("F ").append(rel).append(" (").append(k.length()).append(" B)\n")
                    val name = k.name.lowercase()
                    if (k.length() in 1..8192 && (name.endsWith(".log") || name.endsWith(".txt") || name.endsWith(".settings"))) {
                        try {
                            val txt = k.readText().takeLast(1500)
                            sb.append("--- ").append(k.name).append(" ---\n").append(txt).append("\n--- end ---\n")
                        } catch (_: Exception) {}
                    }
                }
            }
        }
        walk(root, 0)
        return sb.toString()
    }

    /**
     * Tampilkan log tes dengan tombol "Salin" (seluruh log ke clipboard) —
     * dialog hanya menampilkan awal+akhir log bila kepanjangan, tapi yang
     * disalin selalu log penuh. Log lengkap juga ditulis ke filesDir/logs/<nama>.
     */
    private fun showLogDialog(title: String, header: String, body: String, fileName: String) {
        val full = header + body
        val logFile = File(File(filesDir, "logs").apply { mkdirs() }, fileName)
        try { logFile.writeText(full) } catch (_: Exception) {}
        // Salinan yang bisa dilihat user: /sdcard/Android/data/com.ck2droid/files/logs/<nama>
        try {
            val extDir = getExternalFilesDir(null)
            if (extDir != null) File(File(extDir, "logs").apply { mkdirs() }, fileName).writeText(full)
        } catch (_: Exception) {}
        val shown = if (body.length > 6000)
            body.take(1000) + "\n… (${body.length - 6000} karakter dilewati — pakai Salin untuk log lengkap) …\n" + body.takeLast(5000)
        else body
        // Ringkasan khusus diagnostik file: semua baris [CK2OPEN] (open/fopen guest) — 40 terakhir
        val openLines = body.lines().filter { it.contains("[CK2OPEN]") }
        val openSection = when {
            openLines.isEmpty() -> ""
            openLines.size > 40 -> "\n\n[CK2OPEN ${openLines.size} baris — 40 terakhir]\n" + openLines.takeLast(40).joinToString("\n")
            else -> "\n\n[CK2OPEN ${openLines.size} baris]\n" + openLines.joinToString("\n")
        }
        androidx.appcompat.app.AlertDialog.Builder(this@MainActivity)
            .setTitle(title)
            .setMessage(header + "\n" + openSection + "\n\n" + shown + "\n\nLog lengkap: " + logFile.absolutePath)
            .setPositiveButton("Salin") { _, _ ->
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                cm.setPrimaryClip(ClipData.newPlainText("CK2Droid log", full))
                toast("Log disalin (${full.length} karakter)")
            }
            .setNegativeButton("Tutup", null)
            .show()
    }

    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_SHORT).show()
}
