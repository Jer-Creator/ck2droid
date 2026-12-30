#!/bin/sh
# ─────────────────────────────────────────────────────────────
#  build-gl4es-x64.sh — build gl4es sebagai libGL.so.1 GUEST (x86_64 glibc)
#
#  Kenapa x86_64 (bukan arm64 host wrapper)? SDL2 di dalam ck2 memanggil
#  GLX (glXChooseVisual/glXCreateContext/glXSwapBuffers/glXGetProcAddress)
#  lewat libGL.so.1. Server X kita tidak punya ekstensi GLX, jadi libGL
#  Mesa gagal membuat context ("OpenGL Version: " kosong). gl4es adalah
#  libGL pengganti: GLX diemulasikan di client, GL diterjemahkan ke
#  EGL+GLES2 (Android native, lewat box64 wrap libEGL.so.1/libGLESv2.so.2).
#
#  Hasil: app/src/main/assets/rootfs/lib/libGL.so.1 (menimpa libGL Mesa;
#         Mesa disimpan sebagai libGL.so.1.mesa).
# ─────────────────────────────────────────────────────────────
set -e

SRC=".deps-cache/gl4es"
BUILD=".deps-cache/gl4es-x64-build"
OUT="app/src/main/assets/rootfs/lib"
GL4ES_COMMIT="${GL4ES_COMMIT:-master}"

if [ ! -d "$SRC" ]; then
  echo "==> Unduh gl4es ($GL4ES_COMMIT)…"
  mkdir -p .deps-cache
  rm -rf .deps-cache/gl4es.tar.gz
  curl -sSL -m 180 "https://codeload.github.com/ptitSeb/gl4es/tar.gz/refs/heads/$GL4ES_COMMIT" -o .deps-cache/gl4es.tar.gz
  tar xzf .deps-cache/gl4es.tar.gz -C .deps-cache
  mv .deps-cache/gl4es-* "$SRC"
fi

echo "==> Konfigurasi CMake (x86_64, X11 + EGL via dlopen, GLES2)…"
rm -rf "$BUILD"
cmake -S "$SRC" -B "$BUILD" \
  -DCMAKE_BUILD_TYPE=Release \
  -DGBM=OFF \
  -DNOX11=OFF \
  -DNOEGL=OFF \
  -DUSE_CCACHE=OFF

echo "==> Build…"
cmake --build "$BUILD" -j"$(nproc)"

GLFILE=$(find "$BUILD" "$SRC/lib" -name 'libGL.so.1' -type f 2>/dev/null | head -1)
if [ -z "$GLFILE" ]; then
  echo "ERROR: libGL.so.1 hasil build tidak ditemukan"
  find "$BUILD" "$SRC" -name 'libGL*' 2>/dev/null | head
  exit 1
fi
echo "    ketemu: $GLFILE"
file "$GLFILE" 2>/dev/null || true

mkdir -p "$OUT"
if [ -f "$OUT/libGL.so.1" ] && [ ! -f "$OUT/libGL.so.1.mesa" ]; then
  cp "$OUT/libGL.so.1" "$OUT/libGL.so.1.mesa"
fi
cp "$GLFILE" "$OUT/libGL.so.1"
ls -la "$OUT/libGL.so.1" "$OUT/libGL.so.1.mesa" 2>/dev/null || true
