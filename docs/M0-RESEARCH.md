# M0 — Riset dependensi CK2 Linux x86_64

Tujuan: sebelum menanam runtime, ketahui persis apa yang diminta binary `ck2`.

## Fakta dari sumber resmi

- Steam appid **203770**, platform Linux: **Ubuntu 16.04 x64** → ELF **x86_64**.
- Minimum: Pentium IV 2.4 GHz, RAM 4 GB, storage 2 GB, GPU Radeon HD 6750 / GT 320 → **OpenGL 2.1**.
- Base game gratis (sejak 2019); DLC berbayar. Pengguna harus memiliki file sendiri.
- Windows build pakai DirectX 9 (`ck2game.exe`) — **bukan target**; fallback kalau jalur Linux
  buntu: Wine + box86 + DXVK (jauh lebih berat).

## Yang belum diketahui (harus diukur di M0 dengan file nyata)

- Daftar `DT_NEEDED` binary `ck2` dan library yang dibundel Paradox (kemungkinan: SDL2, OpenAL atau
  FMod, libcurl, libz, libpng, libstdc++/libgcc, libsteam_api.so).
- `RPATH`/`RUNPATH` dan apakah binary dipanggil lewat wrapper script `ck2` → `ck2.bin`.
- Apakah Steam DRM aktif untuk build Linux; apakah `steam_api.so` bisa distub atau butuh steam diin.
- Lokasi save Linux: `~/.local/share/Paradox Interactive/Crusader Kings II/save games` atau
  `~/Documents/Paradox Interactive/...` (dua-duanya perlu dipetakan ke HOME palsu).
- Lokasi `~/.paradox` (settings.txt, dlc_load.json) — perlu write-access.

## Cara mengukur (jalankan di PC/Linux dengan file game sendiri)

```sh
sh scripts/m0-inspect.sh /path/ke/folder/ck2
```

Skrip menjalankan `file`, `readelf -d`, `ldd`, `strings` pada `ck2`/`ck2.bin`, mendaftar semua `.so`
bundel, dan menulis laporan ke `m0-report.txt`.

## Checklist dekomposisi grafis

- [ ] Apakah CK2 butuh OpenGL 2.1 core atau compatibility (fixed function)?
- [ ] Apakah shader-nya GLSL versi rendah (gl4es bisa) atau GL 3.x (perlu Zink)?
- [ ] Resolusi minimal yang bisa dibaca UI (960x540 vs 1024x576 vs 1280x720).
- [ ] Argumen CLI yang dipakai (windowed/fullscreen, `-debug`, `-dx9`).

## Uji cepat box64 (tanpa file game)

Program statik x86_64 sederhana (`busybox echo hello`) dijalankan lewat box64 aarch64 untuk
memastikan dynarec aktif di lingkungan target. Hasil dicatat di [M0-BOX64-TEST.md](M0-BOX64-TEST.md).