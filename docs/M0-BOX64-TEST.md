# M0/M2 — Uji box64 (status)

Tujuan: pastikan box64 aarch64 bisa dibangun untuk Android dan menjalankan binary x86_64
(`ck2`) di perangkat target.

## Percobaan 1 — sandbox Android (PRoot Alpine, Infinix Note 12 / Helio G96)

- `apk add cmake build-base` di sandbox terhenti: ruang sisa perangkat ~4 GB, proses di-kill
  (signal 9) sebelum compilasi box64 dimulai. Tidak dilanjutkan.

## Percobaan 2 — GitHub Actions + NDK r26.3 (BERHASIL, run 52557412781 / ci-7)

- box64 **v0.4.4**, NDK 26.3.11579264, `-DARM64=1 -DANDROID=1 -DBAD_SIGNAL=ON -DNOGIT=ON`,
  `-DANDROID_PLATFORM=android-28`, `-DCMAKE_BUILD_TYPE=Release`.
- Dua tambalan yang dibutuhkan agar bisa dikompilasi dengan bionic:
  1. `src/libtools/threads.c`: 4 guard `#ifndef TERMUX` disamakan jadi
     `#if !defined(TERMUX) && !defined(ANDROID)` (bionic tidak punya
     `pthread_attr_get/setinheritsched`, `pthread_mutexattr_get/setprotocol`).
  2. `android-28`: `glob()/globfree()` (dipakai `src/steam.c`) baru ada di API 28.
- Hasil: `libbox64.so` ELF64 **AArch64, PIE**, interpreter `/system/bin/linker64`,
  NEEDED hanya `libc.so libm.so libdl.so`; ukuran 22,4 MB setelah strip AGP
  (72 MB mentah). Terbungkus di `app-debug.apk` ci-7 (12,4 MB).
- Perubahan runtime: `NativeBridge.init(filesDir, cacheDir, nativeLibraryDir)` tidak lagi
  `System.loadLibrary("box64")` (box64 = executable, bukan shared lib), melainkan mencari
  `nativeLibraryDir/libbox64.so`, memanggil `setBox64Binary(path)` (JNI baru), lalu
  `testBox64()` mengecek izin exec.

## Diuji di perangkat — Infinix Note 12 (X670, Helio G96, Android 13) — BERHASIL (APK ci-11)

Output dialog "Tes box64 (hello x86_64)" (2026-12-30):

```
box64Loaded = true
versi   = Box64 arm64 v0.4.4 nogit with Dynarec built on Dec 29 2026 17:02:45
binary  = /data/user/0/com.ck2droid/files/x64test/hello (9264 byte)

exit=0
sh: lscpu: inaccessible or not found
hello from x86_64 via box64
```

- [x] `nativeLibraryDir/libbox64.so` bisa di-exec dari app (useLegacyPackaging=true).
- [x] box64 + **Dynarec** menjalankan ELF x86_64 statik (`hello`): `exit=0`, output benar.
- [ ] Dynarec dengan `BOX64_LOG=1` — belum dicoba (belum perlu).
- Catatan: baris `sh: lscpu: inaccessible or not found` berasal dari box64 sendiri yang
      memanggil `lscpu` untuk mendeteksi CPU (tidak ada di Android) — tidak berbahaya, box64
      tetap memakai jalur deteksi cadangan.
- Catatan: box64 hasil build ini butuh API ≥ 28; di perangkat API 26–27 box64 tidak akan
  bisa dimuat (app menampilkan pesan gagal, UI lain tetap jalan).
- [ ] Catatan: box64 hasil build ini butuh API ≥ 28; di perangkat API 26–27 box64 tidak
      akan bisa dimuat (app menampilkan pesan gagal, UI lain tetap jalan).