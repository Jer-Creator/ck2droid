# M3 — Rencana: layar pertama (X server + SDL2 + gl4es)

Status M2: `libbox64.so` sudah di APK dan `box64 --version` bisa dijalankan. Langkah berikutnya
menghidupkan **jendela game**. Dokumen ini mencatat desain yang dipilih dan alternatifnya.

## Kenapa X server, bukan langsung ANativeWindow?

CK2 Linux adalah aplikasi **SDL2 + X11** (`libSDL2-2.0.so.0`, `libGL.so.1`, `libGLU.so.1`).
Di Android tidak ada X server, jadi salah satu dari dua jalur harus dipilih:

### Jalur A (dipilih): X server mini in-process + gl4es

```
ck2 (ELF x86_64, emulasi box64)
  ├─ libSDL2-2.0.so.0 (x86_64)  → SDL video driver "x11" → connect DISPLAY=:0
  ├─ libGL.so.1 = gl4es (x86_64, NDK x86_64) → GLX client → X11 + EGL/GLESv2
  └─ libc/pthread/etc            → emulasi libc box64
        │  X11 protokol (unix socket abstract / file di filesDir)
        ▼
  X server mini (C, di dalam libck2droid.so)
        │  ANativeWindow + EGL/GLES (via NDK, atau SurfaceView + GLThread)
        ▼
  layar Android
```

- gl4es **implementasi GLX sendiri** (libGL.so.1): ia tidak minta server GLX; cukup X server
  core (CreateWindow, MapWindow, PutImage/ShmPutImage, event keyboard/mouse).
- gl4es di x86_64 butuh EGL + GLESv2: bisa `libEGL.so`/`libGLESv2.so` emulasi x86_64 Android
  (NDK ABI x86_64) atau wrapped host (box64 punya wrapper libEGL/GLESv2). Sesuai urutan:
  1) x86_64 Android (bionic) gl4es + EGL/GLESv2 x86_64, karena box64 memang dibuat untuk itu.
- X server mini: implementasi subset X11 core + ekstensi minimum yang dicek SDL2/Xlib:
  BIG-REQUESTS, MIT-SHM (opsional; bisa dijawab "tidak ada"), XInput2/XKB (opsional, SDL2
  punya fallback core), RANDR (SDL2 minta versi; jawab 1.1 minimal), XFIXES (idem).
  Referensi: Termux:X11 (server Xorg di Proot) & proyek `xserver/` RimDroid.

### Jalur B (cadangan): SDL2 Android + Vulkan/Zink

Pakai `libSDL2.so` Android bawaan (driver "android", ANativeWindow langsung) yang di-wrap box64
(`wrappedsdl2`), lalu GL via Zink+Turnip. Lebih sedikit kode X11, tapi CK2 mengharapkan
perilaku SDL2 desktop (GLX window, WM hints, clipboard) — rawan. Disimpan sebagai fallback bila
shader CK2 tidak cocok dengan gl4es.

## Yang harus ada di APK (M3)

| Komponen | Target | Ukuran kira-kira | Status |
|---|---|---|---|
| `libbox64.so` | aarch64 Android, NDK r26 | 22 MB | ✅ ada (M2) |
| X server mini (`libck2x11.so` atau menyatu) | aarch64 Android | ? | ❌ |
| `libEGL.so`, `libGLESv2.so` guest | x86_64 Android (NDK) | ~1–2 MB | ❌ |
| `libGL.so.1` (gl4es) | x86_64 Android | ~1 MB | ❌ |
| `libSDL2-2.0.so.0` + X11 client libs (libX11, libxcb, libXext…) | x86_64 Linux (Ubuntu 16.04 era) | ~3–6 MB | ❌ ambil dari paket, atau bawa sendiri |
| Shim audio (`libopenal.so.1`) | x86_64 atau wrapped | ? | ❌ (M5) |

Catatan: sebagian library di atas **sudah ada di folder CK2 milik pengguna** (Paradox membundel
beberapa `.so`). M0-inspect (`scripts/m0-inspect.sh`) menentukan mana yang harus disediakan app.

## Setup X11 minimum untuk SDL2 (urutan kerja)

1. Socket listen di `filesDir/.X11-unix/X0` — `DISPLAY=:0` dengan `XLOCAL`/`X11_USE_UNIX=1`?
   Xlib mengunci path `/tmp/.X11-unix/X0`; di Android path `/tmp` tidak bisa ditulis app →
   pakai `libxcb` yang mendukung **abstract socket** (`@/tmp/.X11-unix/X0`) atau bungkus
   `connect()` lewat shim. Alternatif: X server juga listen TCP `127.0.0.1:6000`, `DISPLAY=127.0.0.1:0`
   (libX11 boleh koneksi TCP; xauth dimatikan dengan `-ac`/cookie kosong).
2. Connection Setup: jawab sukses, kirim vendor "CK2Droid", 1 screen 24-bit TrueColor, visual
   yang diminta (GLX visual list dari gl4es).
3. Request inti: CreateWindow/DestroyWindow, MapWindow/Unmap, ConfigureWindow, ChangeProperty,
   GrabPointer/UngrabPointer, QueryPointer, GetInputFocus, GetGeometry, TranslateCoordinates,
   WarpPointer, SendEvent, PutImage, CreatePixmap/FreePixmap, GC.
4. Event: Expose, ConfigureNotify, ClientMessage (WM_DELETE), KeyPress/Release, ButtonPress/Release,
   MotionNotify, FocusIn/Out.
5. Glx: gl4es meminta visual GLX lewat X11 (VisualID). X server harus mengiklankan visual 24/32-bit
   dan `glXGetProcAddress` angka dari libGL guest.

## Langkah praktis (urutan commit)

1. **M3.0 (sudah):** uji `hello` x86_64 lewat box64 dari app ("Tes box64").
2. **M3.1:** fetcher dependensi guest (Ubuntu 16.04/18.04 x86_64 packages) ke `assets/x64libs/`:
   `libSDL2-2.0.so.0`, `libX11.so.6`, `libxcb.so.1`, `libXext.so.6`, `libXrandr.so.2`, …
   CI simpan daftar & sha256.
3. **M3.2:** build gl4es untuk Android x86_64 (NDK) → `libGL.so.1` + `libGLU.so.1` di
   `assets/x64libs/`. gl4es perlu EGL/GLESv2: pakai NDK-provided stub di x86_64 atau wrapped host.
4. **M3.3:** X server mini — mulai dari koneksi + CreateWindow + PutImage (tampilkan kotak warna
   di SurfaceView). Tes dengan `xeyes`/`xclock` x86_64 kecil, atau program Xlib buatan sendiri.
5. **M3.4:** jalankan SDL2 demo (renderer software) di X server mini → kotak bergerak.
6. **M3.5:** gl4es: `glxgears` (x86_64) di X server mini.
7. **M4:** CK2 (`ck2` dari folder pengguna) sampai menu utama.

## Risiko & mitigasi

- **X server mini terlalu besar** → pakai subset yang benar-benar disentuh SDL2/Xlib/gl4es,
  dicatat dari log (`SDLPROTO`/xcb debug). Bila mentok, pakai Termux:X11 (LGPL) sebagai basis.
- **gl4es GLSL** → CK2 GL 2.1; jika shader gagal, ganti Zink + Turnip (Vulkan di Mali-G57 didukung).
- **Penyimpanan perangkat** → sisa ruang ~1 GB di perangkat pengembangan; libs guest (~6 MB) + data
  game (~1.5 GB) harus muat. App menampilkan peringatan bila < 2 GB.
- **Steam DRM** → `libsteam_api.so` dari folder game; bila gagal auth, siapkan mode `-noSteam`
  / stub (hanya untuk file milik pengguna).