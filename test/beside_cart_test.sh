#!/bin/sh
# Run with no cart, the player plays <name>.wasc beside it, <name> its own
# file name (src/main.c cart_beside_exe): a renamed player and its cart ship
# as one game. The control: the same player with no cart beside it prints its
# usage and exits 1.
#
# Run: sh test/beside_cart_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
DIR="${TMPDIR:-/tmp}/wasmcart-beside-test.$$"
mkdir -p "$DIR"
cp "$RUN" "$DIR/snakegame"
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1
fail=0
# the control first: nothing beside it
timeout 30 "$DIR/snakegame" > "$DIR/log" 2>&1
status=$?
if [ $status -eq 1 ] && grep -q "^Usage:" "$DIR/log"; then
  echo "  ok    control: no cart beside the player, usage and exit 1"
else
  echo "*** FAIL control: with no cart beside it the player exited $status"; cat "$DIR/log"; fail=1
fi
cp "$HERE/snake.wasc" "$DIR/snakegame.wasc"
"$DIR/snakegame" --fixed-step 16 > "$DIR/log" 2>&1 &
PID=$!
for i in $(seq 1 150); do
  grep -q "loaded snake" "$DIR/log" && break
  kill -0 $PID 2>/dev/null || break
  sleep 0.2
done
kill $PID 2>/dev/null
wait $PID 2>/dev/null
if grep -q "loaded snake" "$DIR/log"; then
  echo "  ok    no arguments but options: the player plays snakegame.wasc beside it"
else
  echo "*** FAIL the player did not load the cart beside it"; cat "$DIR/log"; fail=1
fi
rm -rf "$DIR"
[ $fail -eq 0 ] && echo "all beside-cart checks passed"
exit $fail
