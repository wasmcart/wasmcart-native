#!/bin/sh
# glCompressedTexImage3D and glGetStringi (wasmcart.h declares both since
# wasmcart 0.45.0; src/gl_imports.cpp serves them).
#
# Fixtures (test/gl/*.wasc) are copies of wasmcart's test/fixtures, built from
# its bc7array.c, which describes them:
#   bc7array          uploads an 8x8, 2-layer BC7 GL_TEXTURE_2D_ARRAY a mip
#                     level at a time with glCompressedTexImage3D and draws
#                     four 32-pixel columns: layer 0 level 0 red, layer 1
#                     level 0 green, layer 1 level 1 blue, and white when
#                     glGetStringi(GL_EXTENSIONS, i) named every extension
#                     GL_NUM_EXTENSIONS counts, GL_EXT_texture_compression_bptc
#                     among them
#   bc7array_control  the same cart built with -DCONTROL: no uploads, and the
#                     names enumerated with GL_VENDOR. Every column must fail
#                     (the control: a check it passes checks nothing)
#
# GL carts run headless on SDL's offscreen driver.
#
# Run: sh test/gl_compressed_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
FX="$HERE/gl"
OUT="${TMPDIR:-/tmp}/wasmcart-gl-compressed-test.$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
fail=0
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1

# run CART NAME: wasmcart-run with --shot 5, stopped by SIGINT once the shot
# exists or the player exits on its own. Leaves NAME.log, NAME.ppm (if any)
# and NAME.status in $OUT. The cart is copied first: its .sav goes beside it.
run() {
  cart=$1; name=$2
  cp "$FX/$cart.wasc" "$OUT/$cart.wasc"
  "$RUN" "$OUT/$cart.wasc" --fixed-step 16 --shot 5 "$OUT/$name.ppm" > "$OUT/$name.log" 2>&1 &
  pid=$!
  i=0
  while [ $i -lt 80 ] && kill -0 $pid 2>/dev/null && [ ! -f "$OUT/$name.ppm" ]; do sleep 0.25; i=$((i + 1)); done
  sleep 0.3
  kill -INT $pid 2>/dev/null
  i=0
  while [ $i -lt 40 ] && kill -0 $pid 2>/dev/null; do sleep 0.25; i=$((i + 1)); done
  kill -KILL $pid 2>/dev/null
  wait $pid
  echo $? > "$OUT/$name.status"
}

# pixel NAME X Y -> "r,g,b" from a binary PPM (P6, maxval 255)
pixel() {
  [ -f "$OUT/$1.ppm" ] || { echo none; return; }
  node -e '
    const b = require("fs").readFileSync(process.argv[1]); let o = 0, t = [];
    while (t.length < 4) { let e = o; while (b[e] > 32) e++; t.push(b.slice(o, e).toString()); o = e + 1; }
    const w = +t[1], x = +process.argv[2], y = +process.argv[3];
    console.log([...b.slice(o + (y * w + x) * 3, o + (y * w + x) * 3 + 3)].join(","));
  ' "$OUT/$1.ppm" "$2" "$3"
}

ok()  { echo "  ok    $1"; }
bad() { echo "*** FAIL $1"; fail=1; }
# is NAME X WANT DESC: the column's pixel is WANT
is()  { p=$(pixel "$1" "$2" 16); if [ "$p" = "$3" ]; then ok "$1: $4 ($p)"; else bad "$1: $4: got $p, want $3 (log: $OUT/$1.log)"; fi; }
# isnt NAME X WANT DESC: the column's pixel is anything but WANT
isnt(){ p=$(pixel "$1" "$2" 16); if [ "$p" != "$3" ] && [ "$p" != none ]; then ok "$1: $4 ($p)"; else bad "$1: $4: got $p (log: $OUT/$1.log)"; fi; }
clean(){ s=$(cat "$OUT/$1.status"); if [ "$s" -lt 128 ] || [ "$s" = 130 ]; then ok "$1: exits without crashing ($s)"; else bad "$1: died with status $s"; fi; }

echo "glCompressedTexImage3D: a BC7 2D array, a mip level at a time; glGetStringi(GL_EXTENSIONS, i)"
run bc7array bc7
is    bc7 16  "255,1,1"     "layer 0, level 0 samples red"
is    bc7 48  "1,255,1"     "layer 1, level 0 samples green"
is    bc7 80  "1,1,255"     "layer 1, level 1 samples blue"
is    bc7 112 "255,255,255" "glGetStringi named every extension, GL_EXT_texture_compression_bptc among them"
if grep -q 'trapped\|GL error' "$OUT/bc7.log"; then bad "bc7: no trap or GL error (log: $OUT/bc7.log)"; else ok "bc7: no trap or GL error"; fi
clean bc7

echo "control: no uploads, names enumerated with GL_VENDOR"
run bc7array_control ctl
isnt  ctl 16  "255,1,1"     "control: layer 0 is not red"
isnt  ctl 48  "1,255,1"     "control: layer 1 is not green"
isnt  ctl 80  "1,1,255"     "control: level 1 is not blue"
isnt  ctl 112 "255,255,255" "control: the strings check fails"
clean ctl

if [ $fail = 0 ]; then echo "all GL compressed texture checks passed"; else cat "$OUT"/*.log; echo "FAILED"; fi
exit $fail
