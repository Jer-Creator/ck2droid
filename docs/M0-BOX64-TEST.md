# M0 — Uji box64 (status)

Tujuan: pastikan box64 aarch64 bisa menjalankan binary x86_64 statik (`busybox echo hello`) di
lingkungan seperti perangkat target.

## Percobaan 1 — sandbox Android (PRoot Alpine, Infinix Note 12 / Helio G96)

- `apk add cmake build-base` di sandbox terhenti: ruang sisa perangkat ~4 GB, proses di-kill
  (signal 9) sebelum compilasi box64 dimulai. Belum ada hasil.
- Rencana berikut (M2): build box64 di GitHub Actions (ubuntu-latest, NDK r26, `-DANDROID=1
  -DARM64=1`), lalu uji di perangkat lewat app / `adb` atau test JNI `testBox64()`.

## Yang perlu dibuktikan sebelum M3

- [ ] `libbox64.so` hasil NDK bisa di-`dlopen` (desain: `useLegacyPackaging=true` + extract
      native libs → `nativeLibraryDir`, agar lolos W^X Android 10+).
- [ ] box64 menjalankan ELF x86_64 sederhana (kode keluar 0, output benar).
- [ ] Dynarec aktif (`BOX64_DYNAREC=1`, `BOX64_LOG=1` menunjukkan blok diterjemahkan) di
      Helio G96 (Cortex-A76/A55, ARMv8.2).
- [ ] Alternatif tanpa NDK: build box64 statik di Linux aarch64 lalu bundle sebagai
      `libbox64.so` — hanya dipakai bila jalur NDK gagal.