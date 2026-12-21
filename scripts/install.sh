#!/bin/bash
# Install the compiled library to /usr/local (requires root)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NEW="$ROOT/build/libfprint/libfprint-2.so.2.0.0"
D="${LIBDIR:-/usr/local/lib/x86_64-linux-gnu}"
REAL="libfprint-2.so.2.0.0"
SONAME="libfprint-2.so.2"

[ "$(id -u)" -eq 0 ] || { echo "ERROR: run with sudo"; exit 1; }
[ -f "$NEW" ] || { echo "ERROR: $NEW does not exist (run build.sh first)"; exit 1; }
grep -aq 'FpiDeviceGoodixTls511' "$NEW" || { echo "ERROR: library missing TLS 511 driver"; exit 1; }

# On a clean installation the destination directory may not exist yet.
mkdir -p "$D"

# Stop fprintd before replacing the library (it has the .so mapped).
echo "== Stopping fprintd =="
systemctl stop fprintd 2>/dev/null || true

echo "== Installing $REAL to $D =="
# Copy into the destination directory and rename: atomic replacement and
# without following symlinks. Do not touch backup copies (*.bak-*), which the
# previous loop used to overwrite by mistake.
TMP="$D/.$REAL.install.$$"
trap 'rm -f "$TMP"' EXIT
install -m 755 "$NEW" "$TMP"
mv -fT "$TMP" "$D/$REAL"
trap - EXIT

# Canonical links: -f replaces previous files/links (even broken ones).
ln -sfn "$REAL" "$D/$SONAME"
ln -sfn "$SONAME" "$D/libfprint-2.so"

ldconfig

echo "== Verification =="
TARGET=$(readlink -f "$D/$SONAME") || {
  echo "ERROR: could not resolve $D/$SONAME"; exit 1; }
echo "target: $TARGET"
[ -f "$TARGET" ] || { echo "ERROR: $TARGET does not exist"; exit 1; }
md5sum "$NEW" "$TARGET"
[ "$(md5sum < "$NEW" | cut -d' ' -f1)" = "$(md5sum < "$TARGET" | cut -d' ' -f1)" ] || {
  echo "FAILURE: md5 mismatch"; exit 1; }
echo "OK: library with reset 2048 installed"
