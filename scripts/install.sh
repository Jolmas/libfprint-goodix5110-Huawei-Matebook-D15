#!/bin/bash
# Instalar la libreria compilada en /usr/local (requiere root)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NEW="$ROOT/build/libfprint/libfprint-2.so.2.0.0"
D=/usr/local/lib/x86_64-linux-gnu

[ "$(id -u)" -eq 0 ] || { echo "ERROR: ejecutar con sudo"; exit 1; }
[ -f "$NEW" ] || { echo "ERROR: no existe $NEW (corre build.sh primero)"; exit 1; }
grep -aq 'FpiDeviceGoodixTls511' "$NEW" || { echo "ERROR: libreria sin driver TLS 511"; exit 1; }

echo "== Sobrescribiendo todos los libfprint-2.so* =="
for f in "$D"/libfprint-2.so*; do
  [ -f "$f" ] && [ ! -L "$f" ] || continue
  cp -f "$NEW" "$f"
  chmod 755 "$f"
  echo "  -> $f"
done

ldconfig

echo "== Deteniendo fprintd =="
systemctl stop fprintd 2>/dev/null || true

echo "== Verificacion =="
TARGET=$(readlink -f "$D/libfprint-2.so.2")
echo "objetivo: $TARGET"
md5sum "$NEW" "$TARGET"
[ "$(md5sum < "$NEW" | cut -d' ' -f1)" = "$(md5sum < "$TARGET" | cut -d' ' -f1)" ] || {
  echo "FALLO: md5 distinto"; exit 1; }
echo "OK: libreria con reset 2048 instalada"
