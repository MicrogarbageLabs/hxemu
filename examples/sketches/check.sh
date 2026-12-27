#!/usr/bin/env bash
# examples/sketches/check.sh [HXEMU_RUN] -- compiles each sketch here with
# arduino-cli (arduino:avr, which arduino-cli core install arduino:avr puts
# in ~/.arduino15) and runs it, unmodified, on an emulated Uno with the real
# Optiboot from that core, checking what it does. Not part of `hxide test`:
# it needs arduino-cli and the Arduino AVR core, which hxemu doesn't ship.
set -euo pipefail
cd "$(dirname "$0")/../.."
run=${1:-dist/hxemu-run/release/hxemu-run}
command -v arduino-cli >/dev/null || { echo "check.sh: needs arduino-cli (and arduino-cli core install arduino:avr)"; exit 2; }
[ -x "$run" ] || { echo "check.sh: no $run (hxide build release -t hxemu-run)"; exit 2; }
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
fails=0
check() {   # name, what it should say (a grep -E pattern), how to run it
    local name=$1 want=$2; shift 2
    local got
    got=$("$run" --fqbn arduino:avr:uno "$@" "$out/$name/$name.ino.hex" < /dev/null 2>&1 || true)
    if grep -Eq "$want" <<<"$got"; then echo "ok   $name"; else echo "FAIL $name: wanted /$want/, got:"; echo "$got" | head -20; fails=$((fails + 1)); fi
}
for dir in examples/sketches/*/; do
    name=$(basename "$dir")
    arduino-cli compile --fqbn arduino:avr:uno --output-dir "$out/$name" "$dir" > "$out/$name.log" 2>&1 || {
        echo "FAIL $name: it doesn't compile"; cat "$out/$name.log"; fails=$((fails + 1)); }
done
check Blink       '^1\.0000[0-9]+ LED_BUILTIN 1$'                 --trace LED_BUILTIN --time 1100ms
check SerialEcho  'millis after delay\(100\): 100'               --time 300ms
check WireBME280  'T=23\.4[45] C  P=9876[5-8] Pa  H=52\.[23] %'  --bme280 23.45,98765,52.3 --time 600ms
check Peripherals 'A0 reads 512'                                 --analog A0=2.5 --time 300ms
printf '200ms u1.reset\n' > "$out/reset.stim"
check SerialEcho  '^1\.5[0-9]+ LED_BUILTIN Z$'                   --stimulus "$out/reset.stim" --trace LED_BUILTIN --time 1800ms
[ "$fails" = 0 ] && echo "check.sh: every sketch did what it should" || { echo "check.sh: $fails failed"; exit 1; }
