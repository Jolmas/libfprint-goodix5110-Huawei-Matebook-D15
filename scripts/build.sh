#!/bin/bash
# Compilar libfprint parcheada (Goodix TLS 5110, reset 2048)
set -euo pipefail

cd "$(dirname "$0")/.."
BUILD=build

echo "== Verificando valor del reset =="
grep -q 'GOODIX_511_RESET_NUMBER (2048)' libfprint/drivers/goodixtls/goodix511.h || {
  echo "ERROR: GOODIX_511_RESET_NUMBER no es 2048"; exit 1; }

echo "== Configurando meson (solo driver goodixtls511) =="
MESON_ARGS=(--buildtype=release --prefix=/usr -Ddrivers=goodixtls511)
if [ -d "$BUILD" ]; then
  meson setup "$BUILD" "${MESON_ARGS[@]}" --wipe
else
  meson setup "$BUILD" "${MESON_ARGS[@]}"
fi

echo "== Compilando =="
ninja -C "$BUILD"

LIB="$BUILD/libfprint/libfprint-2.so.2.0.0"
grep -aq 'FpiDeviceGoodixTls511' "$LIB" || { echo "ERROR: sin driver TLS 511"; exit 1; }
echo "OK: $LIB"
