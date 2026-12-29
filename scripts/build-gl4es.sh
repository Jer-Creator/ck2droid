#!/bin/sh
# ─────────────────────────────────────────────────────────────
#  build-gl4es.sh — cross-compile gl4es (OpenGL 2.1 → GLES) untuk Android arm64
#
#  Prasyarat: Android NDK r26+ ($ANDROID_NDK_HOME), cmake, git
#  Hasil: app/src/main/jniLibs/arm64-v8a/libGL.so.1  (host libGL untuk box64 wrap)
#         (dicoba dulu di M3.2 — jalur host wrapper)
# ─────────────────────────────────────────────────────────────
set -e

if [ -z "$ANDROID_NDK_HOME" ]; then
  echo "ERROR: set ANDROID_NDK_HOME dulu"
  exit 1
fi

NDK="$ANDROID_NDK_HOME"
TOOLCHAIN="$NDK/build/cmake/android.toolchain.cmake"
SRC=".deps-cache/gl4es"
BUILD=".deps-cache/gl4es-build"
OUT="app/src/main/jniLibs/arm64-v8a"
GL4ES_COMMIT="${GL4ES_COMMIT:-master}"

if [ ! -d "$SRC" ]; then
  echo "==> Unduh gl4es ($GL4ES_COMMIT)…"
  mkdir -p .deps-cache
  curl -sSL -m 180 "https://codeload.github.com/ptitSeb/gl4es/tar.gz/refs/heads/$GL4ES_COMMIT" -o .deps-cache/gl4es.tar.gz
  tar xzf .deps-cache/gl4es.tar.gz -C .deps-cache
  mv .deps-cache/gl4es-* "$SRC"
fi

echo "==> Konfigurasi CMake (Android arm64, NOX11 + EGL, GLES2)…"
cmake -S "$SRC" -B "$BUILD" \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DANDROID=ON \
  -DUSE_ANDROID_LOG=ON

echo "==> Build…"
cmake --build "$BUILD" -j"$(nproc)"

echo "==> Salin libGL.so.1…"
mkdir -p "$OUT"
# gl4es menaruh hasil link di <src>/lib/libGL.so.1 (bukan di build dir)
GLFILE=$(find "$BUILD" "$SRC/lib" -name 'libGL.so.1' -type f 2>/dev/null | head -1)
if [ -z "$GLFILE" ]; then
  echo "ERROR: libGL.so.1 tidak ditemukan di hasil build"
  find "$BUILD" "$SRC" -name 'libGL*' 2>/dev/null | head
  exit 1
fi
echo "    ketemu: $GLFILE"
ls -la "$(dirname "$GLFILE")" 
cp "$GLFILE" "$OUT/libgl4es.so"
ls -la "$OUT/libgl4es.so"