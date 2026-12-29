#!/bin/sh
# m0-inspect.sh — inventaris dependensi binary CK2 Linux x86_64.
# Jalankan di Linux (PC/WSL) pada folder instalasi CK2 milikmu sendiri.
#   sh scripts/m0-inspect.sh /path/ke/folder/ck2 > m0-report.txt
set -e

DIR="${1:-.}"
OUT="${2:-m0-report.txt}"
{
  echo "== CK2 M0 report =="
  echo "dir: $DIR"
  date
  echo
  echo "== kandidat binary =="
  ls -la "$DIR"/ck2 "$DIR"/ck2.bin 2>/dev/null || true
  echo
  for BIN in "$DIR/ck2" "$DIR/ck2.bin"; do
    [ -f "$BIN" ] || continue
    echo "== $BIN =="
    file "$BIN"
    echo "-- program headers (interp/needed/rpath) --"
    readelf -l "$BIN" 2>/dev/null | grep -E 'interpreter|INTERP' || true
    readelf -d "$BIN" 2>/dev/null | grep -E 'NEEDED|RPATH|RUNPATH|SONAME' || true
    echo "-- ldd --"
    ldd "$BIN" 2>&1 || true
    echo "-- GL / SDL strings --"
    strings -a "$BIN" | grep -Ei 'libGL|libSDL|libopenal|libfmod|libcurl|libsteam|glX|shader|version 1\.' | sort -u | head -60
    echo
  done
  echo "== bundled .so di folder game =="
  find "$DIR" -maxdepth 2 -name '*.so*' -exec sh -c 'echo "$1"; file "$1"' _ {} \; 2>/dev/null | head -80
  echo
  echo "== direktori & DLC =="
  ls -d "$DIR"/common "$DIR"/game "$DIR"/gfx "$DIR"/map "$DIR"/history "$DIR"/dlc 2>/dev/null || true
  ls "$DIR/dlc" 2>/dev/null | head -40
  echo "jumlah entri dlc: $(ls "$DIR/dlc" 2>/dev/null | wc -l)"
  echo
  echo "== total ukuran =="
  du -sh "$DIR" 2>/dev/null || true
} > "$OUT"
echo "Laporan ditulis ke $OUT"