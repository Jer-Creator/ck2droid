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

## Yang perlu dibuktikan sebelum M3 (uji di perangkat)

- [ ] `nativeLibraryDir/libbox64.so` bisa di-exec dari app (useLegacyPackaging=true) → di APK
      ini yang diuji: Settings harus menampilkan `Box64: Box64 arm64 v0.4.4 nogit`.
- [ ] box64 menjalankan ELF x86_64 sederhana (kode keluar 0, output benar) → tombol
      **"Tes box64 (hello x86_64)"** di kartu Konfigurasi: harus muncul `exit=0` dan teks
      `hello from x86_64 via box64`.
- [ ] Dynarec aktif (`BOX64_DYNAREC=1`, `BOX64_LOG=1`) di Helio G96 (Cortex-A76/A55, ARMv8.2).
- [ ] Catatan: box64 hasil build ini butuh API ≥ 28; di perangkat API 26–27 box64 tidak
      akan bisa dimuat (app menampilkan pesan gagal, UI lain tetap jalan).