#!/bin/sh
# --quality N: wc_host_info_t.preferred_quality (wasmcart SPEC.md,
# "wc_host_info_t"). test/hostquality.wasc and test/hostquality_legacy.wasc
# are wasmcart's fixtures (test/fixtures/hostquality.c): the first sets
# WC_FLAG_HOST_QUALITY and copies preferred_quality into the debug field
# `quality` at wc_init; the legacy one has the 24-byte struct (threads only)
# and a sentinel word right after it, in the debug field `sentinel`.
#
#   1. --quality 4: the cart reads 4
#   2. no --quality: the cart reads 0 (no preference)
#   3. --quality 9: refused, exit 1, the cart never starts
#   control: the legacy cart with --quality 5 keeps its sentinel 0x5e771e15
#      (1584864789): a player that wrote offset 24 for every cart fails it
#
# 2D carts present with GL: headless on SDL's offscreen driver.
#
# Run: sh test/quality_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
OUT="${TMPDIR:-/tmp}/wasmcart-quality-test.$$"
mkdir -p "$OUT"
pid=
trap 'kill -KILL $pid 2>/dev/null; rm -rf "$OUT"' EXIT
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1
cp "$HERE/hostquality.wasc" "$HERE/hostquality_legacy.wasc" "$OUT/"

field() { # DUMP NAME -> its JSON value
  node -e 'try { console.log(JSON.stringify(JSON.parse(require("fs").readFileSync(process.argv[1], "utf8"))[process.argv[2]])) } catch (e) { console.log("none") }' "$1" "$2"
}
# dump CART NAME [options]: run until the debug state after frame 2 is written
dump() {
  cart=$1; name=$2; shift 2
  "$RUN" "$OUT/$cart" --fixed-step 16 --debug-dump 2 "$OUT/$name.json" "$@" > "$OUT/$name.log" 2>&1 &
  pid=$!
  n=0
  while [ ! -s "$OUT/$name.json" ] && [ $n -lt 200 ] && kill -0 $pid 2>/dev/null; do sleep 0.1; n=$((n + 1)); done
  sleep 0.2
  kill -INT $pid 2>/dev/null; n=0; while [ $n -lt 40 ] && kill -0 $pid 2>/dev/null; do sleep 0.25; n=$((n + 1)); done
  kill -KILL $pid 2>/dev/null; wait $pid 2>/dev/null; pid=
}
fail=0
t() { if [ "$2" = "$3" ]; then echo "  ok    $1 ($2)"; else echo "  FAIL  $1: got $2, want $3"; fail=1; fi; }

dump hostquality.wasc q4 --quality 4
t "--quality 4: the cart reads 4" "$(field "$OUT/q4.json" quality)" 4
dump hostquality.wasc q0
t "no --quality: the cart reads 0" "$(field "$OUT/q0.json" quality)" 0
"$RUN" "$OUT/hostquality.wasc" --quality 9 > "$OUT/q9.log" 2>&1
t "--quality 9: refused with exit 1" "$?" 1
grep -q -- "--quality needs 0 to 5" "$OUT/q9.log" || { echo "  FAIL  --quality 9: no reason in the log"; fail=1; }
dump hostquality_legacy.wasc legacy --quality 5
t "control: a cart without WC_FLAG_HOST_QUALITY keeps the word at 24" "$(field "$OUT/legacy.json" sentinel)" 1584864789

if [ $fail -ne 0 ]; then echo "*** FAIL quality_test"; exit 1; fi
echo "quality_test: all passed"
