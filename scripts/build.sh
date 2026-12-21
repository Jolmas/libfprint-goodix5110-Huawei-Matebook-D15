#!/bin/bash
# Build patched libfprint (Goodix TLS 5110, reset 2048)
set -euo pipefail

cd "$(dirname "$0")/.."
BUILD=build

echo "== Checking reset value =="
grep -q 'GOODIX_511_RESET_NUMBER (2048)' libfprint/drivers/goodixtls/goodix511.h || {
  echo "ERROR: GOODIX_511_RESET_NUMBER is not 2048"; exit 1; }

echo "== Configuring meson (goodixtls511 driver only) =="
MESON_ARGS=(--buildtype=release --prefix=/usr -Ddrivers=goodixtls511)
if [ -d "$BUILD" ]; then
  meson setup "$BUILD" "${MESON_ARGS[@]}" --wipe
else
  meson setup "$BUILD" "${MESON_ARGS[@]}"
fi

echo "== Building =="
ninja -C "$BUILD"

LIB="$BUILD/libfprint/libfprint-2.so.2.0.0"
grep -aq 'FpiDeviceGoodixTls511' "$LIB" || { echo "ERROR: missing TLS 511 driver"; exit 1; }
echo "OK: $LIB"
