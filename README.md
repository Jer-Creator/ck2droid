# CK2Droid — Crusader Kings II di Android

Port komunitas **Crusader Kings II (build Linux x86_64)** ke Android ARM64 lewat **Box64** —
tanpa root, tanpa Wine.

> **Status: v0.1.0-scaffold (M1).** UI, deteksi folder game, pengaturan, dan pipeline CI/APK sudah
> jalan. **Gameplay belum bisa** — runtime `libbox64.so` + X server + gl4es baru ditanam di M2–M4.
> Lihat [docs/PLAN.md](docs/PLAN.md) dan [docs/M0-RESEARCH.md](docs/M0-RESEARCH.md).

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
- CI: push ke `main` → APK debug → artifact + GitHub Release (`ci-<n>`). Tag `v*` → release rilis.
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