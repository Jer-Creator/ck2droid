#!/bin/sh
# ─────────────────────────────────────────────────────────────
#  build-box64.sh — cross-compile Box64 untuk Android arm64
#
#  Prasyarat:
#    - Android NDK r26+ (set $ANDROID_NDK_HOME)
#    - cmake >= 3.22, git, make
#
#  Hasil: app/src/main/jniLibs/arm64-v8a/libbox64.so
#         (sebenarnya executable box64 PIE, diberi nama libbox64.so
#          supaya ikut ter-package Android dan terekstrak ke
#          nativeLibraryDir yang boleh di-exec — trik W^X Android 10+)
# ─────────────────────────────────────────────────────────────
set -e

if [ -z "$ANDROID_NDK_HOME" ]; then
  echo "ERROR: set ANDROID_NDK_HOME ke folder NDK kamu"
  echo "  contoh: export ANDROID_NDK_HOME=\$HOME/Android/Sdk/ndk/26.3.11579264"
  exit 1
fi

NDK="$ANDROID_NDK_HOME"
TOOLCHAIN="$NDK/build/cmake/android.toolchain.cmake"
BOX64_TAG="${BOX64_TAG:-v0.4.4}"
SRC=".deps-cache/box64"
BUILD=".deps-cache/box64-build"
OUT="app/src/main/jniLibs/arm64-v8a"

if [ ! -f "$SRC/CMakeLists.txt" ]; then
  echo "==> Clone Box64 $BOX64_TAG…"
  rm -rf "$SRC"
  git clone --depth 1 --branch "$BOX64_TAG" https://github.com/ptitSeb/box64.git "$SRC"
fi

# ── Patch: bionic Android tidak punya pthread_attr_get/setinheritsched dan
#    pthread_mutexattr_get/setprotocol. Box64 v0.4.4 hanya meng-guard 4 fungsi
#    itu dengan #ifndef TERMUX (bukan ANDROID), padahal build ANDROID=1 berdiri
#    sendiri tanpa TERMUX. Samakan perlakuannya dengan #if !defined(TERMUX)
#    && !defined(ANDROID) seperti yang sudah dipakai di tempat lain.
THREADS_C="$SRC/src/libtools/threads.c"
if [ -f "$THREADS_C" ] && grep -q '^#ifndef TERMUX$' "$THREADS_C"; then
  echo "==> Patch threads.c (guard TERMUX → TERMUX/ANDROID)"
  sed -i 's/^#ifndef TERMUX$/#if !defined(TERMUX) \&\& !defined(ANDROID)/' "$THREADS_C"
fi

# ── Patch: glibc-compat shims untuk bionic. box64 di Android me-resolve libc.so.6
#    lewat dlsym ke bionic, padahal lib guest (libuuid, libstdc++, libX11, ...)
#    minta simbol glibc yang tidak diekspor bionic (__errno_location, __ctype_b_loc,
#    dgettext, __strtof_l, __assert_fail, ...) → R_X86_64_JUMP_SLOT gagal,
#    lib tidak bisa dimuat. Patch ini menambah implementasi my_* + entri GOM/GOWM.
GLIBC_PATCH="scripts/patches/box64-android-glibc-compat.patch"
if [ -f "$GLIBC_PATCH" ] && ! grep -q 'GOM(__errno_location' "$SRC/src/wrapped/wrappedlibc_private.h"; then
  echo "==> Patch box64 (glibc-compat shims untuk bionic)"
  git -C "$SRC" apply --whitespace=nowarn "$(pwd)/$GLIBC_PATCH" 2>/dev/null \
    || patch -p1 -d "$SRC" -i "$(pwd)/$GLIBC_PATCH"
fi

# ── Patch: lib native Android tidak ada dengan nama glibc (libEGL.so.1,
#    libGLESv2.so.2). Bionic dlopen("libEGL.so.1") gagal. Fallback: bila env
#    CK2_NATIVE_LIBS=<dir> diset, coba dlopen(<dir>/<name>) dulu (di situ
#    dipasang symlink libEGL.so.1 -> /system/lib64/libEGL.so).
python3 - <<'PYPATCH'
p = ".deps-cache/box64/src/wrapped/wrappedlib_init.h"
s = open(p).read()
if "CK2_NATIVE_LIBS" not in s:
    old = "        lib->w.lib = dlopen(MAPNAME(Name), RTLD_LAZY | RTLD_GLOBAL);"
    new = ("        lib->w.lib = NULL;\n"
           "        { const char* ck2nd = getenv(\"CK2_NATIVE_LIBS\");\n"
           "          if(ck2nd) { char ck2path[1024];\n"
           "            snprintf(ck2path, sizeof(ck2path), \"%s/%s\", ck2nd, MAPNAME(Name));\n"
           "            lib->w.lib = dlopen(ck2path, RTLD_LAZY | RTLD_GLOBAL); } }\n"
           "        if(!lib->w.lib) lib->w.lib = dlopen(MAPNAME(Name), RTLD_LAZY | RTLD_GLOBAL);")
    assert old in s, "anchor dlopen tidak ditemukan di wrappedlib_init.h"
    s = s.replace(old, new, 1)
    if "#include <stdio.h>" not in s.split("#define")[0]:
        s = "#include <stdio.h>\n#include <stdlib.h>\n" + s
    open(p, "w").write(s)
    print("    patch wrappedlib_init.h OK")
else:
    print("    patch wrappedlib_init.h sudah ada")
PYPATCH

echo "==> Konfigurasi CMake untuk Android arm64…"
cmake -S "$SRC" -B "$BUILD" \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DCMAKE_BUILD_TYPE=Release \
  -DARM64=1 \
  -DANDROID=1 \
  -DBAD_SIGNAL=ON \
  -DNOGIT=ON \
  -DCMAKE_INSTALL_PREFIX="$BUILD/install"

echo "==> Build…"
cmake --build "$BUILD" -j"$(nproc)"

echo "==> Mencari hasil build…"
BIN=$(find "$BUILD" -maxdepth 2 -type f \( -name 'box64' -o -name 'libbox64.so*' \) | head -1)
if [ -z "$BIN" ]; then
  echo "ERROR: hasil build (box64 / libbox64.so) tidak ditemukan di $BUILD"
  find "$BUILD" -maxdepth 2 -type f -executable | head -20
  exit 1
fi

echo "==> Menyalin $BIN → $OUT/libbox64.so"
mkdir -p "$OUT"
cp "$BIN" "$OUT/libbox64.so"
chmod 755 "$OUT/libbox64.so"

echo "==> Selesai: $OUT/libbox64.so ($(wc -c < "$OUT/libbox64.so") byte)"
if command -v readelf >/dev/null 2>&1; then
  readelf -h "$OUT/libbox64.so" | grep -E 'Class|Machine|Type' || true
fi
