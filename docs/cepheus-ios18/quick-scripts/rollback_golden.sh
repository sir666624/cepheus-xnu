#!/usr/bin/env bash
# Roll back by fastboot-booting fast-golden (never flashes / erases anything).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BOOT="$ROOT/out/cepheus/final/fast-golden/boot-cepheus-fast-golden-0273amp1.img"
WANT=26a45d57492a0a768802472a066053329679c9faff143a064baf18dbe0419cdb

if [ ! -f "$BOOT" ]; then
  echo "missing fast-golden boot: $BOOT"
  exit 1
fi
if command -v sha256sum >/dev/null 2>&1; then
  got=$(sha256sum "$BOOT" | awk '{print $1}')
  if [ "$got" != "$WANT" ]; then
    echo "fast-golden SHA mismatch: got=$got want=$WANT"
    exit 1
  fi
fi

FB="${FASTBOOT:-}"
if [ -z "$FB" ]; then
  for c in "$ROOT/platform-tools/fastboot.exe" "$ROOT/platform-tools/fastboot"; do
    [ -x "$c" ] && FB="$c" && break
  done
fi
[ -n "$FB" ] || FB=fastboot

devs=$("$FB" devices 2>/dev/null | tr -d '\r' | grep -v '^[[:space:]]*$' || true)
if [ -z "$devs" ]; then
  echo "no fastboot device detected."
  echo "hold POWER + VOL-DOWN for 10-15 s to enter fastboot, then rerun this script."
  exit 1
fi
echo "fastboot device: $devs"
echo "booting fast-golden..."
"$FB" boot "$BOOT"
rc=$?
echo "rollback exit=$rc at $(date +%H:%M:%S)"
exit $rc
