# CK2Droid — Crusader Kings II di Android

Port komunitas **Crusader Kings II (build Linux x86_64)** ke Android ARM64 lewat **Box64** —
tanpa root, tanpa Wine.

> **Status: M2.** UI, deteksi folder game, pengaturan, CI/APK jalan; **box64 (libbox64.so) sudah
> tertanam di APK** dan bisa diuji dari app (tombol "Tes box64" → menjalankan program `hello`
> x86_64). **Gameplay belum bisa** — X server + gl4es baru ditanam di M3–M4.
> Lihat [docs/PLAN.md](docs/PLAN.md), [docs/M3-PLAN.md](docs/M3-PLAN.md),
> [docs/M0-RESEARCH.md](docs/M0-RESEARCH.md).

CK2Droid **tidak menyertakan file game**. Kamu butuh build Linux CK2 milik sendiri (Steam appid
203770 — base game gratis).

## Arsitektur (target akhir)

```
┌──────────────────────────────────────┐
│  CK2Droid app (Kotlin)               │ onboarding, SAF folder picker, settings, kontrol
├──────────────────────────────────────┤
│  JNI bridge + runtime (C/C++)        │
│   • box64        x86_64 → ARM64      │ dynarec + interpreter
│   • X server mini                    │ protokol X11 (M3)
│   • libSDL2 (wrapped, driver x11)    │
│   • gl4es        OpenGL 2.1 → GLES   │ M3; cadangan: Zink + Turnip
│   • shim audio/input                 │ M5/M6
├──────────────────────────────────────┤
│  ck2 (ELF x86_64) + common/gfx/dlc   │ file game milik pengguna
└──────────────────────────────────────┘
```

Kenapa Linux native, bukan Windows + Wine? CK2 punya build Linux resmi (OpenGL 2.1, x86_64), jadi
Box64 cukup menerjemahkan instruksi CPU — tanpa Wine, tanpa DXVK, tanpa proot.

## Yang sudah ada di M1

- Onboarding izin **"Akses semua file"** (wajib untuk membaca folder game di storage).
- Pemilih folder via SAF → path POSIX; deteksi otomatis `ck2` **yang benar-benar ELF x86-64** dan
  berada di folder dengan `common/` atau `gfx/` (maks 3 level subfolder).
- Mendeteksi build Windows (`ck2game.exe`) dan memberi tahu bahwa yang dibutuhkan build Linux.
- Verifikasi: binary ELF, folder wajib (`common history map gfx interface localisation`), jumlah
  DLC di `dlc/`, total ukuran.
- Pengaturan: profil perangkat (Helio/Mali vs Snapdragon), renderer (gl4es/Zink), resolusi, preset
  Box64, batas FPS, audio/VSync.
- Native layer (JNI + box64 runner + SDL shim) sudah terkompilasi; `box64_runner` sudah memakai env
  CK2/X11 (DISPLAY, SDL_VIDEODRIVER=x11, LIBGL_ES/LIBGL_GL).
- **M2:** `libbox64.so` (box64 v0.4.4, NDK r26.3, android-28, PIE aarch64) dibangun di CI dan
  ikut di dalam APK; tombol **"Tes box64 (hello x86_64)"** menjalankan program x86_64 statik
  kecil lewat box64 dan menampilkan exit code + output. **Sudah teruji di perangkat**
  (Infinix Note 12 / Helio G96, Android 13): `exit=0`, `hello from x86_64 via box64`,
  `Box64 arm64 v0.4.4 nogit with Dynarec`.
- CI: push ke `main` → APK debug → artifact + GitHub Release (`ci-<n>`); workflow `box64.yml`
  membangun `libbox64.so` saja (artifact + rilis `box64-ci-<n>`). Tag `v*` → release rilis.
- APK rilis pertama: https://github.com/Jer-Creator/ck2droid/releases/tag/ci-2
  (unduh `app-debug.apk`; uninstall versi lama dulu bila ada).

## Build lokal

Butuh Android SDK 34, NDK 26.3.11579264, CMake 3.22.1, JDK 17.

```bash
gradle :app:assembleDebug
# APK: app/build/outputs/apk/debug/app-debug.apk
```

> APK debug dari CI ditandatangani keystore baru setiap run → **uninstall versi lama dulu** sebelum
> install APK baru.

## Rencana berikutnya

| Tahap | Isi |
|---|---|
| M0 | Riset dependensi binary CK2 Linux (lihat `docs/M0-RESEARCH.md`, `scripts/m0-inspect.sh`) |
| M2 | Cross-compile box64 aarch64 → `libbox64.so`; `box64 --version` + program hello x86_64 jalan di app |
| M3 | X server mini + SDL2 + gl4es: jendela game / GL context pertama |
| M4 | CK2 sampai main menu |
| M5 | In-game, save (`Documents/Paradox Interactive/...`), DLC/mod |
| M6 | Kontrol sentuh, audio, FPS cap, performa |

## Lisensi komponen

box64 (MIT), gl4es (MIT), SDL2 (zlib), X server (LGPL). Aset dan biner CK2 tetap milik pengguna.