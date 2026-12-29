# CK2Droid — Rencana Proyek

Port **Crusader Kings II (build Linux x86_64, Steam 203770)** ke Android ARM64, tanpa root.
Pengguna menyediakan file game sendiri; aplikasi tidak membundel aset atau DLC berlisensi.

## Keputusan arsitektur (ringkas)

| Lapisan | Pilihan | Alasan |
|---|---|---|
| Emulasi CPU | box64 (dynarec + interpreter) | CK2 punya binary Linux x86_64 → tanpa Wine |
| Display | X server mini in-process + SDL2 (driver x11) | CK2 Linux = SDL2 + X11 |
| Grafis | gl4es (GL 2.1 → GLES 2/3) | Jalur paling matang; fallback Zink+Turnip |
| Audio | shim OpenAL/SDL → AAudio | CK2 pakai OpenAL/FMod di Linux |
| Input | touch → mouse + overlay kontrol + keyboard virtual | UI CK2 penuh klik kanan/hover |
| Penyimpanan | folder SAF dipetakan ke path POSIX + HOME palsu | CK2 butuh `~/.paradox` & Documents |

## Milestone

- **M0 Riset** — dapatkan file CK2 Linux milik sendiri, jalankan `readelf -d`/`ldd`, catat semua
  dependensi (SDL2, GL, OpenAL, curl, libsteam_api), uji box64 di PC x86_64 / Termux.
- **M1 Scaffold** — repo `ck2droid`, UI (onboarding, SAF folder picker, deteksi file game,
  pengaturan), CI GitHub Actions → APK debug di Releases.
- **M2 box64 hidup** — libbox64.so dari CI, `box64 --version` + binary hello x86_64 jalan.
- **M3 Layar pertama** — X server + SDL2 wrapped + gl4es: jendela / GE tampil.
- **M4 CK2 main menu** — shim lib tambahan, HOME palsu, argumen Unity? tidak — argumen SDL
  resolusi 960x540, `-opengl`.
- **M5 In-game** — save/load, mod, performa.
- **M6 Polish** — kontrol sentuh, audio, FPS cap, bug report.

## Perangkat target

Baseline pengembangan: **Infinix Note 12 (X670), Helio G96 (2x Cortex-A76 2.05 GHz + 6x A55),
Mali-G57 MC2, 8 GB RAM, Android 13**. Bukan flagship — tapi A76 masih ARMv8.2 dan single-thread
setara Snapdragon 720G/732G. Bukti lapangan: port komunitas KSP berjalan ~20 FPS di perangkat ini,
jadi target "bisa dimainkan pelan" realistis dan target flagship tidak diperlukan.

Perkiraan CK2 di G96: menu 30–60 FPS, peta 15–30 FPS (game awal–tengah), akhir game 5–15 FPS.
Bottleneck utama: storage yang tipis (CK2 base ~1,5 GB; DLC bisa menambah beberapa GB) — siapkan
≥4 GB ruang kosong sebelum instalasi.

## Risiko utama

1. **Shader CK2 vs gl4es** — jika gagal, pindah ke Zink + Turnip (Vulkan). Catatan: keberhasilan
   port KSP komunitas di Mali-G57 menunjukkan jalur grafis bisa jalan di GPU ini.
2. **CPU-bound** — simulasi harian CK2 berat di akhir game; G96 cukup untuk awal–tengah.
3. **RAM** — 8 GB di perangkat target, tapi Android + app besar perlu foreground service.
4. **DRM Steam** — cek apakah binary Linux butuh steam_api aktif; siapkan stub / mode offline.

## Catatan operasional

- Setiap build CI memakai debug keystore baru → user harus uninstall sebelum install APK baru.
- Lisensi komponen: box64 (MIT), gl4es (MIT), SDL2 (zlib), xserver (LGPL) — aplikasi tetap milik proyek.
