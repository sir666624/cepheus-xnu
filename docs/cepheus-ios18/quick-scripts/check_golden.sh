#!/usr/bin/env bash
# Verify current golden boot/kernel/userdata SHA256 against STATE.md.
# Stops (exit 1) on mismatch.  Options: --quick  (skip 20GB userdata hash, check size only)
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
STATE="$ROOT/STATE.md"
BOOT="$ROOT/out/cepheus/final/fast-golden/boot-cepheus-fast-golden-0273amp1.img"
KERN="$ROOT/out/cepheus/final/fast-golden/kernel.macho.fast-golden-0273amp1"
UD="$ROOT/out/cepheus/final/fastkey/userdata-root-ios18-golden.simg"
QUICK=0
[ "${1:-}" = "--quick" ] && QUICK=1

if ! command -v sha256sum >/dev/null 2>&1; then
  echo "FAIL: sha256sum not found (run inside WSL/bash)"; exit 2
fi
[ -f "$STATE" ] || { echo "FAIL: missing $STATE"; exit 1; }

grab() { # $1 = field prefix like '- boot:'
  awk -v p="$1" 'index($0,p)==1{f=1;next} f&&/SHA256:/{n=split($0,a,"`"); print a[2]; exit}' "$STATE"
}
WANT_BOOT=$(grab "- boot:")
WANT_KERN=$(grab "- kernel:")
WANT_UD=$(grab "- userdata:")
[ -n "$WANT_BOOT" ] && [ -n "$WANT_KERN" ] && [ -n "$WANT_UD" ] || { echo "FAIL: cannot read SHA256 from STATE.md"; exit 1; }
echo "STATE boot=$WANT_BOOT"
echo "STATE kern=$WANT_KERN"
echo "STATE userdata=$WANT_UD"

fail=0
for pair in "boot:$BOOT:$WANT_BOOT" "kernel:$KERN:$WANT_KERN"; do
  name=${pair%%:*}; rest=${pair#*:}; path=${rest%%:*}; want=${rest#*:}
  if [ ! -f "$path" ]; then echo "FAIL $name missing: $path"; fail=1; continue; fi
  got=$(sha256sum "$path" | awk '{print $1}')
  if [ "$got" = "$want" ]; then echo "OK   $name $got"; else echo "FAIL $name got=$got want=$want"; fail=1; fi
done

if [ ! -f "$UD" ]; then
  echo "FAIL userdata missing: $UD"; fail=1
elif [ "$QUICK" = "1" ]; then
  size=$(stat -c '%s' "$UD" 2>/dev/null || stat -f '%z' "$UD")
  if [ "$size" = "20113166336" ]; then echo "OK   userdata size $size (quick, sha skipped)"; else echo "FAIL userdata size $size"; fail=1; fi
else
  got=$(sha256sum "$UD" | awk '{print $1}')
  if [ "$got" = "$WANT_UD" ]; then echo "OK   userdata $got"; else echo "FAIL userdata got=$got want=$WANT_UD"; fail=1; fi
fi

if [ "$fail" = "0" ]; then echo "RESULT: golden matches STATE (OK)"; else echo "RESULT: golden MISMATCH — STOP"; fi
exit $fail
