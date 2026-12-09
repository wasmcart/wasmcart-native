#!/bin/sh
# GL calls wasmcart's JavaScript host serves that wasmcart.h does not declare
# (src/gl_imports.cpp, "Calls the reference host serves"): occlusion queries,
# glGetFramebufferAttachmentParameteriv and the other glGet* / glIs* of
# src/webgl_imports.js. This host used to stub them (nothing written, 0
# returned), which broke the 3D scene of carts built on three.c and cartwheel.
#
# Fixtures (test/gl/*.wasc, built from test/glparity.c, which describes them):
#   glparity          asks each question and runs two occlusion queries; its
#                     debug fields hold the answers
#   glparity_control  the same cart built with -DCONTROL: it makes none of the
#                     calls, so every field keeps its start value, as it would
#                     on a host that stubs them. Every check must fail
# The cart also writes a 64-byte buffer in 16-byte pieces starting at offset 0:
# glBufferSubData at offset 0 used to re-make the buffer at the size of that
# write, so the later pieces were GL_INVALID_VALUE and never arrived (cartwheel
# keeps every uniform block of a frame in one buffer: its 3D scene broke).
# Also: the player's log names no stubbed gl import for glparity, and with
# WASMCART_GL_ERRORS=1 (glGetError after every GL import) no call of the cart
# raises a GL error.
#
# GL carts run headless on SDL's offscreen driver.
#
# Run: sh test/gl_parity_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
FX="$HERE/gl"
OUT="${TMPDIR:-/tmp}/wasmcart-gl-parity-test.$$"
mkdir -p "$OUT"
pid=
trap 'kill -KILL $pid 2>/dev/null; rm -rf "$OUT"' EXIT
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1 WASMCART_GL_ERRORS=1

# run CART NAME: the cart's debug fields after frame 30 in $OUT/NAME.json, its log in $OUT/NAME.log
run() {
  cp "$FX/$1.wasc" "$OUT/$1.wasc"
  "$RUN" "$OUT/$1.wasc" --fixed-step 16 --debug-dump 30 "$OUT/$2.json" > "$OUT/$2.log" 2>&1 &
  pid=$!
  i=0
  while [ $i -lt 80 ] && kill -0 $pid 2>/dev/null && [ ! -s "$OUT/$2.json" ]; do sleep 0.25; i=$((i + 1)); done
  sleep 0.3
  kill -INT $pid 2>/dev/null
  i=0
  while [ $i -lt 40 ] && kill -0 $pid 2>/dev/null; do sleep 0.25; i=$((i + 1)); done
  kill -KILL $pid 2>/dev/null
  wait $pid 2>/dev/null
  pid=
}
field() { # NAME FIELD -> its JSON value
  node -e 'try { console.log(JSON.stringify(JSON.parse(require("fs").readFileSync(process.argv[1], "utf8"))[process.argv[2]])) } catch (e) { console.log("none") }' "$OUT/$1.json" "$2"
}
# checks NAME: every answer; prints each, returns how many are wrong
checks() {
  bad=0
  t() { got=$(field "$1" "$2"); if [ "$got" = "$3" ]; then echo "  ok    $2 = $got ($4)"; else echo "  FAIL  $2 = $got, want $3 ($4)"; bad=$((bad + 1)); fi; }
  t "$1" fb_type 35863 "a framebuffer's colour attachment: RGBA8 is unsigned normalized"
  t "$1" fb_red 8 "and has 8 red bits"
  t "$1" fb_obj 5890 "and is a texture"
  t "$1" fb0_obj 33304 "the cart's framebuffer 0, asked as GL_BACK, is the default framebuffer"
  t "$1" rb_width 48 "glGetRenderbufferParameteriv"
  t "$1" is_fb 1 "glIsFramebuffer of a framebuffer"
  t "$1" not_fb 0 "glIsFramebuffer of no framebuffer"
  t "$1" is_rb 1 "glIsRenderbuffer"
  t "$1" buf_size 24 "glGetBufferParameteriv"
  t "$1" tex_min 9728 "glGetTexParameteriv: nearest"
  t "$1" uniform 0.25 "glGetUniformfv"
  t "$1" src_len 113 "glGetShaderSource: the length"
  t "$1" src_ok 1 "glGetShaderSource: the text"
  t "$1" attr_on 1 "glGetVertexAttribiv: enabled"
  t "$1" attr_size 2 "glGetVertexAttribiv: size"
  t "$1" q_done 2 "both occlusion query results arrived"
  t "$1" q_seen 1 "a triangle over the screen passed samples"
  t "$1" q_hidden 0 "the same triangle scissored away passed none"
  t "$1" gl_error 0 "glGetError"
  t "$1" ubo_size 64 "a 64-byte buffer written in 16-byte pieces from offset 0 is still 64 bytes"
  t "$1" ubo_error 0 "and every piece was in range"
  p=$(field "$1" prec_bits)
  if [ "$p" != none ] && [ "$p" -gt 0 ] 2>/dev/null; then echo "  ok    prec_bits = $p (glGetShaderPrecisionFormat: a highp float)"; else echo "  FAIL  prec_bits = $p, want more than 0"; bad=$((bad + 1)); fi
  return $bad
}

fail=0
echo "GL calls the reference host serves"
run glparity par
[ "$(field par linked)" = 1 ] || { echo "*** FAIL the fixture's program did not link"; fail=1; }
checks par || fail=1
if grep -q 'stubbed missing import gl\.' "$OUT/par.log"; then echo "  FAIL  a gl import was stubbed: $(grep 'stubbed missing import gl\.' "$OUT/par.log" | tr '\n' ' ')"; fail=1; else echo "  ok    no gl import stubbed"; fi
if ! grep -q 'GL error trace on' "$OUT/par.log"; then echo "  FAIL  WASMCART_GL_ERRORS did not turn the trace on"; fail=1
elif grep -q 'GL error 0x' "$OUT/par.log"; then echo "  FAIL  a call raised a GL error: $(grep 'GL error 0x' "$OUT/par.log" | head -3 | tr '\n' ' ')"; fail=1
else echo "  ok    no GL error from any call (glGetError after every import)"; fi

echo "control: the cart that makes none of the calls (every check must fail)"
run glparity_control ctl
[ "$(field ctl linked)" = 1 ] || { echo "*** FAIL the control's program did not link"; fail=1; }
checks ctl > "$OUT/ctl.checks"
nbad=$?
if [ $nbad = 22 ]; then echo "  ok    control: all 22 checks fail"; else echo "  FAIL  control: $nbad of 22 checks failed"; cat "$OUT/ctl.checks"; fail=1; fi

if [ $fail = 0 ]; then echo "all GL parity checks passed"; else cat "$OUT"/*.log; echo "FAILED"; fi
exit $fail
