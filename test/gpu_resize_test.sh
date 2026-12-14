#!/bin/sh
# A cart that changes its resolution while it runs (wasmcart SPEC.md
# "Resolution changes", GPU carts): the player re-reads the cart's size after
# every wc_render and follows it. The cart's "framebuffer 0" (the redirect)
# takes the new size between two frames, --shot saves the frame at the size
# the cart drew it, and the present letterboxes that frame into the window.
# A framebuffer cart's new size is adopted when its memory backs it.
# A player that kept the first size showed a cropped corner of a larger frame,
# and a smaller frame in the bottom-left corner of the window.
#
# Fixtures (test/gl/*.wasc, built from test/glresize.c, which describes them):
#   glresize       256x192 at load; 512x384 from frame 10 (a grow), 768x432
#                  from frame 20 (a change of aspect), 256x192 from frame 30
#                  (a shrink), 128x96 from frame 40 (below the first size).
#                  Each frame has a red bar across its top, a green bar down
#                  its left, a white square top-left and a magenta square in
#                  its bottom-right corner
#   glresize_dual  the same cart declaring gpu_api 2 with a WebGPU import, as
#                  an engine's one cart for both APIs, run on GL
#   glresize_huge  asks for 9000x100 at frame 5 and keeps drawing 256x192
#   swresize       (test/swresize.wasc, from test/swresize.c) a framebuffer
#                  cart: 64x48 at load, 128x96 from frame 10, 32x24 from frame
#                  20, and from frame 30 a size its memory does not hold
#
# The control is the same player with WASMCART_KEEP_FIRST_SIZE=1, which keeps
# the size the cart had after its first frame as players did before: every
# check of a changed size must fail there.
#
# WASMCART_SHOT_PRESENTED=1 makes --shot save what was presented (headless, a
# stand-in surface of the window's size) instead of the cart's frame.
#
# GL carts run headless on SDL's offscreen driver. (A WebGPU cart resizes its
# own surface: test/wgpu_test.sh, "resized webgpu cart".)
#
# With "window" as the second argument it runs the cart in a real window
# instead (X11; under xvfb-run on a machine without a display): a window the
# cart's size gets the cart's frames directly, a cart that changes size goes
# to the redirect and the letterbox, and back to direct when it fits again.
#
# Run: sh test/gpu_resize_test.sh [path/to/wasmcart-run]
#      xvfb-run -a sh test/gpu_resize_test.sh path/to/wasmcart-run window
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
FX="$HERE/gl"
OUT="${TMPDIR:-/tmp}/wasmcart-gpu-resize-test.$$"
mkdir -p "$OUT"
pid=
trap 'kill -KILL $pid 2>/dev/null; rm -rf "$OUT"' EXIT
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1 WASMCART_GL_ERRORS=1
fail=0

# run CART FRAME NAME [player options and VAR=value...]: frame FRAME of the
# cart in $OUT/NAME.ppm, the log in $OUT/NAME.log
run() {
  cart=$1; frame=$2; name=$3; shift 3
  envs=; opts=
  for a in "$@"; do case "$a" in *=*) envs="$envs $a" ;; *) opts="$opts $a" ;; esac; done
  cp "$FX/$cart.wasc" "$OUT/$cart.wasc"
  : > "$OUT/$name.log"
  env $envs "$RUN" "$OUT/$cart.wasc" --fixed-step 16 $opts --shot "$frame" "$OUT/$name.ppm" > "$OUT/$name.log" 2>&1 &
  pid=$!
  i=0
  while [ $i -lt 120 ] && kill -0 $pid 2>/dev/null && ! grep -q "^wasmcart: frame $frame " "$OUT/$name.log"; do sleep 0.1; i=$((i + 1)); done
  kill -INT $pid 2>/dev/null
  i=0
  while [ $i -lt 40 ] && kill -0 $pid 2>/dev/null; do sleep 0.25; i=$((i + 1)); done
  kill -KILL $pid 2>/dev/null
  wait $pid 2>/dev/null
  pid=
}

# probe NAME WxH "x,y=r,g,b ...": "ok" when $OUT/NAME.ppm is a WxH PPM with
# those pixels (4 of 255 either way), else what is wrong
probe() {
  node -e '
    const [file, size, probes] = process.argv.slice(1);
    let b;
    try { b = require("fs").readFileSync(file); } catch (e) { console.log("no frame saved"); process.exit(); }
    const m = /^P6\n(\d+) (\d+)\n255\n/.exec(b.subarray(0, 32).toString("latin1"));
    if (!m) { console.log("not a PPM"); process.exit(); }
    const w = +m[1], h = +m[2], at = m[0].length, bad = [];
    if (w + "x" + h !== size) bad.push("the frame is " + w + "x" + h + ", want " + size);
    for (const p of probes.split(" ")) {
      const [xy, rgb] = p.split("="), [x, y] = xy.split(",").map(Number), want = rgb.split(",").map(Number);
      const got = x < w && y < h ? [...b.subarray(at + (y * w + x) * 3, at + (y * w + x) * 3 + 3)] : ["outside"];
      if (got.length !== 3 || got.some((v, i) => Math.abs(v - want[i]) > 4)) bad.push("(" + xy + ") is " + got + ", want " + rgb);
    }
    console.log(bad.length ? bad.join("; ") : "ok");
  ' "$OUT/$1.ppm" "$2" "$3"
}

RED=255,26,26 GREEN=26,230,26 WHITE=255,255,255 MAGENTA=255,26,255 BLUE=13,13,51 BLACK=0,0,0
# picture W H: the probes of a whole cart frame of that size: the red bar at
# the top (left of centre, centre, right end), the green bar on the left (top,
# middle, bottom), the white square, the magenta far corner, the background
picture() {
  w=$1; h=$2
  echo "$((w / 2)),$((h / 16))=$RED $((w - 2)),1=$RED $((w / 8 + 4)),$((h / 8 - 2))=$RED" \
    "$((w / 16)),$((h / 2))=$GREEN 1,$((h - 2))=$GREEN $((w / 8 - 2)),$((h / 8 + 4))=$GREEN" \
    "$((w / 8 + 24)),$((h / 8 + 24))=$WHITE" \
    "$((w - 16)),$((h - 16))=$MAGENTA $((w - 2)),$((h - 2))=$MAGENTA $((w - 31)),$((h - 31))=$MAGENTA" \
    "$((w - 40)),$((h - 40))=$BLUE $((w / 2)),$((h / 8 + 4))=$BLUE"
}
# expect WHAT NAME WxH PROBES: the frame must be right
expect() {
  got=$(probe "$2" "$3" "$4")
  if [ "$got" = ok ]; then echo "  ok    $1 ($3)"; else echo "*** FAIL $1: $got"; fail=1; fi
}
# refuse WHAT NAME WxH PROBES: the control: the frame must be wrong
refuse() {
  got=$(probe "$2" "$3" "$4")
  if [ "$got" = ok ]; then echo "*** FAIL control: $1 passed on a player that keeps the first size"; fail=1
  else echo "  ok    control fails: $1 ($(echo "$got" | cut -c1-70))"; fi
}
quiet() { # WHAT NAME: no GL error in the run
  if grep -q "GL error 0x" "$OUT/$2.log"; then echo "*** FAIL $1: $(grep -m1 "GL error 0x" "$OUT/$2.log")"; fail=1; fi
}

if [ "${2:-}" = window ]; then
  if [ -z "${DISPLAY:-}" ]; then echo "*** FAIL no DISPLAY: run it under xvfb-run"; exit 1; fi
  how() { # WHAT NAME FRAME TEXT: the player's line for the shot says TEXT
    if grep -q "^wasmcart: frame $3 .*($4)" "$OUT/$2.log"; then echo "  ok    $1"
    else echo "*** FAIL $1: $(grep "^wasmcart: frame $3 " "$OUT/$2.log" || echo 'no shot')"; fail=1; fi
  }
  echo "in a 256x192 window (X11):"
  run glresize 5 x5 SDL_VIDEODRIVER=x11
  how "frame 5: a window the cart's size takes the cart's frames directly" x5 5 "256x192, direct"
  expect "frame 5" x5 256x192 "$(picture 256 192)"
  run glresize 10 x10 SDL_VIDEODRIVER=x11
  how "frame 10: the grown cart draws into the redirect" x10 10 "512x384, redirect"
  expect "frame 10, a grow" x10 512x384 "$(picture 512 384)"
  run glresize 20 x20 SDL_VIDEODRIVER=x11
  expect "frame 20, a change of aspect" x20 768x432 "$(picture 768 432)"
  run glresize 30 x30 SDL_VIDEODRIVER=x11
  how "frame 30: the window's size again, direct again" x30 30 "256x192, direct"
  expect "frame 30, a shrink" x30 256x192 "$(picture 256 192)"
  run glresize 40 x40 SDL_VIDEODRIVER=x11
  how "frame 40: smaller than the window, the redirect" x40 40 "128x96, redirect"
  expect "frame 40, a shrink below the first size" x40 128x96 "$(picture 128 96)"
  quiet "window frames" x40
  echo "what the window shows (WASMCART_SHOT_PRESENTED=1):"
  run glresize 20 xp20 SDL_VIDEODRIVER=x11 WASMCART_SHOT_PRESENTED=1
  expect "frame 20, 768x432 letterboxed to 256x144" xp20 256x192 \
    "128,10=$BLACK 128,182=$BLACK 128,33=$RED 250,30=$RED 16,96=$GREEN 251,163=$MAGENTA 128,96=$BLUE"
  run glresize 30 xp30 SDL_VIDEODRIVER=x11 WASMCART_SHOT_PRESENTED=1
  expect "frame 30, the cart's own drawing in the window" xp30 256x192 "$(picture 256 192)"
  run glresize 40 xp40 SDL_VIDEODRIVER=x11 WASMCART_SHOT_PRESENTED=1
  expect "frame 40, 128x96 fills the window" xp40 256x192 "128,12=$RED 16,96=$GREEN 240,176=$MAGENTA 252,188=$MAGENTA 128,110=$BLUE"
  run glresize 20 xc20 SDL_VIDEODRIVER=x11 WASMCART_SHOT_PRESENTED=1 WASMCART_KEEP_FIRST_SIZE=1
  refuse "frame 20, 768x432 letterboxed to 256x144" xc20 256x192 \
    "128,10=$BLACK 128,182=$BLACK 128,33=$RED 250,30=$RED 16,96=$GREEN 251,163=$MAGENTA 128,96=$BLUE"
  [ $fail -eq 0 ] && echo "all gpu resize window checks passed" || echo "FAILED"
  exit $fail
fi

# the stages: the frame that asks for a size is still whole at the old one,
# and the first frame after it is whole at the new one
stages="9:256:192:the_frame_that_asks_for_a_new_size_keeps_its_own 10:512:384:a_grow 15:512:384:a_grow,_five_frames_on
20:768:432:a_change_of_aspect 30:256:192:a_shrink 40:128:96:a_shrink_below_the_first_size"

echo "the cart's frame (--shot):"
for s in $stages; do
  f=${s%%:*}; r=${s#*:}; w=${r%%:*}; r=${r#*:}; h=${r%%:*}; what=$(echo "${r#*:}" | tr _ ' ')
  run glresize "$f" "f$f"
  expect "frame $f, $what" "f$f" "${w}x$h" "$(picture "$w" "$h")"
  quiet "frame $f" "f$f"
done
n=$(grep -c "the cart's frame is now" "$OUT/f40.log")
if [ "$n" = 4 ]; then echo "  ok    the player says each of the four changes once"; else echo "*** FAIL the player reported $n size changes, want 4"; fail=1; fi

echo "the control (WASMCART_KEEP_FIRST_SIZE=1):"
for s in $stages; do
  f=${s%%:*}; r=${s#*:}; w=${r%%:*}; r=${r#*:}; h=${r%%:*}; what=$(echo "${r#*:}" | tr _ ' ')
  [ "$w" = 256 ] && continue  # the first size again: right on any player
  run glresize "$f" "c$f" WASMCART_KEEP_FIRST_SIZE=1
  refuse "frame $f, $what" "c$f" "${w}x$h" "$(picture "$w" "$h")"
done

echo "a dual cart (gpu_api 2) run on GL:"
run glresize_dual 20 d20
expect "frame 20, a change of aspect" d20 768x432 "$(picture 768 432)"
run glresize_dual 40 d40
expect "frame 40, a shrink below the first size" d40 128x96 "$(picture 128 96)"

# A preferred size larger than the cart (--res): the redirect is that large,
# and the cart's frame is still its own size, whole.
echo "a preferred size larger than the cart (--res 640x480):"
run glresize 5 p5 --res 640x480
expect "frame 5, the cart's own size" p5 256x192 "$(picture 256 192)"
run glresize 20 p20 --res 640x480
expect "frame 20, grown past the preferred size on one side" p20 768x432 "$(picture 768 432)"
run glresize 40 p40 --res 640x480
expect "frame 40, a shrink" p40 128x96 "$(picture 128 96)"

# What was presented, in a 640x480 window: a 4:3 frame fills it; the 16:9
# frame is 640x360 with a black bar of 60 above and below. Probes are inside
# the scaled bars and squares.
echo "what was presented in a 640x480 window (WASMCART_SHOT_PRESENTED=1):"
full="320,30=$RED 40,240=$GREEN 600,440=$MAGENTA 630,470=$MAGENTA 320,240=$BLUE"
wide="320,30=$BLACK 320,450=$BLACK 320,82=$RED 630,70=$RED 40,240=$GREEN 630,410=$MAGENTA 320,240=$BLUE"
run glresize 5 w5 --res 640x480 WASMCART_SHOT_PRESENTED=1
expect "frame 5, 256x192 fills the window" w5 640x480 "$full"
run glresize 20 w20 --res 640x480 WASMCART_SHOT_PRESENTED=1
expect "frame 20, 768x432 letterboxed" w20 640x480 "$wide"
run glresize 40 w40 --res 640x480 WASMCART_SHOT_PRESENTED=1
expect "frame 40, 128x96 fills the window" w40 640x480 "$full"
quiet "presented frames" w40
run glresize 20 cw20 --res 640x480 WASMCART_SHOT_PRESENTED=1 WASMCART_KEEP_FIRST_SIZE=1
refuse "frame 20, 768x432 letterboxed" cw20 640x480 "$wide"
run glresize 40 cw40 --res 640x480 WASMCART_SHOT_PRESENTED=1 WASMCART_KEEP_FIRST_SIZE=1
refuse "frame 40, 128x96 fills the window" cw40 640x480 "$full"

# A size over the limit per side is refused, said once, and the cart's frame
# stays what it was.
echo "a size over the limit (9000x100):"
run glresize_huge 12 h12
expect "frame 12 is still the first size" h12 256x192 "$(picture 256 192)"
n=$(grep -c "the cart asked for a 9000x100 frame" "$OUT/h12.log")
if [ "$n" = 1 ]; then echo "  ok    the player says so once"; else echo "*** FAIL the refusal was logged $n times, want 1"; fail=1; fi

# A framebuffer cart: the size its memory backs is adopted with the frame that
# asks for it; a size it does not back is refused, said once, and the frame
# stays what it was. (SDL's software renderer: no GPU for a headless run.)
echo "a framebuffer cart:"
swpic() { echo "$(($1 / 2)),$(($2 / 16))=$RED $(($1 - 1)),0=$RED $(($1 / 16)),$(($2 / 2))=$GREEN 0,$(($2 - 1))=$GREEN" \
  "$(($1 - 4)),$(($2 - 4))=$MAGENTA $(($1 - 1)),$(($2 - 1))=$MAGENTA $(($1 / 2)),$(($2 / 2))=$BLUE"; }
FX="$HERE"
run swresize 5 s5 SDL_RENDER_DRIVER=software
expect "frame 5, the size at load" s5 64x48 "$(swpic 64 48)"
run swresize 10 s10 SDL_RENDER_DRIVER=software
expect "frame 10, a grow" s10 128x96 "$(swpic 128 96)"
run swresize 25 s25 SDL_RENDER_DRIVER=software
expect "frame 25, a shrink" s25 32x24 "$(swpic 32 24)"
run swresize 35 s35 SDL_RENDER_DRIVER=software
expect "frame 35, after a size its memory does not hold" s35 32x24 "$(swpic 32 24)"
n=$(grep -c "the cart asked for a 70000x70000 frame" "$OUT/s35.log")
if [ "$n" = 1 ]; then echo "  ok    the player says so once"; else echo "*** FAIL the refusal was logged $n times, want 1"; fail=1; fi
run swresize 10 sc10 SDL_RENDER_DRIVER=software WASMCART_KEEP_FIRST_SIZE=1
refuse "frame 10, a grow" sc10 128x96 "$(swpic 128 96)"
run swresize 25 sc25 SDL_RENDER_DRIVER=software WASMCART_KEEP_FIRST_SIZE=1
refuse "frame 25, a shrink" sc25 32x24 "$(swpic 32 24)"

[ $fail -eq 0 ] && echo "all gpu resize checks passed" || echo "FAILED"
exit $fail
