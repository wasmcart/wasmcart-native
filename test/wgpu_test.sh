#!/bin/sh
# WebGPU carts in wasmcart-run (SPEC.md, "WebGPU").
#
# Needs a build configured with WASMCART_WGPU_JS_DIR and NATIVE_DAWN_DIR (so
# build/wgpu/ exists) and a WebGPU adapter. Runs headless on SDL's offscreen
# driver: the cart renders into its host-owned texture and --shot reads it.
#
# Fixtures (test/wgpu/*.wasc) are copies of wasmcart's test/fixtures, whose C
# sources describe them:
#   wgpucart     (a counting wc_alloc) host device, "#canvas" surface, a
#                compute result read back with
#                mapAsync (the background turns (42,0,255)), an error scope,
#                32 MB of memory growth
#   wgpucart031  wgpucart as built before wasmcart 0.32 (malloc, no wc_alloc):
#                stopped with the missing-allocator error
#   dualgpu      imports gl AND WebGPU; WebGPU draws green
#   dualgpu_bad  calls glClear whatever the host selected; must trap
#   gpuapi2/3    gpu_api values the cart does not back; refused
#   wgpufake     imports a WebGPU function the glue lacks; refused
#   wasicart     wgpucart built with wasi-sdk (wasip1-threads, two workers)
#   wgpuedges    reconfigures its surface from 128x96 to 160x120 at frame 10
#                and draws blue from then on. It asks for 8192-texel textures to
#                get a device above the host's and destroys that device, so it
#                runs at compatibility mode: a core host device already has
#                them, so it would be handed the host's device and destroy it
#   wgpulost     destroys the host's device at frame 5, as a driver reset
#                loses it
#   wgpubc7      reads wgpuDeviceHasFeature(host device, TextureCompressionBC);
#                where it has it (wasmcart 0.45.0: the host device carries
#                each compressed texture feature the adapter has), uploads one
#                BC7 block of (255,129,65) and draws it over the frame, else
#                draws black
#
# Every run must also EXIT cleanly: teardown with GPU work in flight used to
# abort or segfault in node::FreeEnvironment.
#
# Run: sh test/wgpu_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
FX="$HERE/wgpu"
OUT="${TMPDIR:-/tmp}/wasmcart-wgpu-test.$$"
mkdir -p "$OUT"
fail=0
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy

if [ ! -d "$(dirname "$RUN")/wgpu" ]; then
  echo "*** FAIL $(dirname "$RUN")/wgpu is missing: configure with WASMCART_WGPU_JS_DIR and NATIVE_DAWN_DIR"
  exit 1
fi

# run CART FRAME NAME [env...]: wasmcart-run with --shot FRAME, stopped by SIGINT
# once the shot exists (or the player exits on its own). Leaves
# $OUT/NAME.log, $OUT/NAME.ppm (if any) and $OUT/NAME.status.
run() {
  cart=$1; frame=$2; name=$3; shift 3
  rm -f "$OUT/$name.ppm"
  env "$@" "$RUN" "$FX/$cart.wasc" --fixed-step 16 --shot "$frame" "$OUT/$name.ppm" > "$OUT/$name.log" 2>&1 &
  pid=$!
  i=0
  while [ $i -lt 120 ] && kill -0 $pid 2>/dev/null && [ ! -f "$OUT/$name.ppm" ]; do sleep 0.25; i=$((i + 1)); done
  sleep 0.3
  kill -INT $pid 2>/dev/null
  wait $pid
  echo $? > "$OUT/$name.status"
}

# pixel NAME X Y -> "r,g,b" from a binary PPM (P6, maxval 255)
pixel() {
  node -e '
    const b = require("fs").readFileSync(process.argv[1]); let o = 0, t = [];
    while (t.length < 4) { let e = o; while (b[e] > 32) e++; t.push(b.slice(o, e).toString()); o = e + 1; }
    const w = +t[1], x = +process.argv[2], y = +process.argv[3];
    console.log([...b.slice(o + (y * w + x) * 3, o + (y * w + x) * 3 + 3)].join(","));
  ' "$OUT/$1.ppm" "$2" "$3"
}

check() {  # check WHAT GOT WANT
  if [ "$2" = "$3" ]; then echo "  ok    $1"; else echo "*** FAIL $1: got '$2', want '$3'"; fail=1; fi
}
has() {  # has WHAT NAME PATTERN
  if grep -q "$3" "$OUT/$2.log"; then echo "  ok    $1"; else echo "*** FAIL $1: no '$3' in $OUT/$2.log"; fail=1; fi
}

run wgpucart 8 wgpucart
check "webgpu cart: triangle"                           "$(pixel wgpucart 128 110 2>/dev/null)" "255,128,64"
check "webgpu cart: compute result reached the cart"   "$(pixel wgpucart 2 2 2>/dev/null)" "42,0,255"
check "webgpu cart: clean exit"                        "$(cat "$OUT/wgpucart.status")" "0"

has   "webgpu cart: the adapter it got is logged"         wgpucart "wasmcart-run: WebGPU on "
# the hot imports (pass state and draws, queue writes) call Dawn's C API
# directly (src/wgpu_imports.cpp); every object they named had its handle
has   "webgpu cart: the hot imports call Dawn directly"   wgpucart "WebGPU imports call Dawn directly"
check "webgpu cart: no native call fell back to the glue" "$(grep -c 'named an object with no native handle' "$OUT/wgpucart.log")" "0"
# a test run (--fixed-step) keeps Dawn's validation; a player's run skips it
has   "webgpu cart: a test run keeps Dawn's validation"   wgpucart "Dawn validation on"

# Built before wasmcart 0.32: malloc/free, no wc_alloc. wasmcart 0.32 never
# uses a cart's malloc, so its first mapped range (asked for inside a mapAsync
# callback) cannot get cart memory: the glue keeps the error and the next frame
# stops the cart with it, exactly as for a cart with no allocator at all.
# (test/wgpu_alloc_test.c checks the wc_alloc path itself on wgpucart.)
run wgpucart031 8 old031
has   "malloc-only WebGPU cart: stopped, naming the call and wc_alloc/wc_free" old031 "wasmcart: wc_render trapped: wasmcart: WebGPU emwgpuBufferGetConstMappedRange must write into the cart's memory, but the cart does not export wc_alloc/wc_free (its malloc, if any, is not used)"
has   "malloc-only WebGPU cart: the cart stops"            old031 "cart trapped, exiting"
check "malloc-only WebGPU cart: no compute result"          "$(grep -c 'frame 8 ->' "$OUT/old031.log")" "0"
check "malloc-only WebGPU cart: no deprecation warning"     "$(grep -ci 'deprecat' "$OUT/old031.log")" "0"
check "malloc-only WebGPU cart: exits without crashing"     "$(cat "$OUT/old031.status")" "0"

# The host device carries texture-compression-bc where the adapter has it
# (every GPU this suite runs on does): the cart's BC7 texture is sampled.
# Control: with wasmcart 0.44's build/wgpu/src/wgpu/host.js (a device with no
# features) the frame is black and this check fails.
run wgpubc7 6 bc7
check "BC7 texture on the host device: its colour"       "$(pixel bc7 16 16 2>/dev/null)" "255,129,65"
check "BC7 texture on the host device: clean exit"       "$(cat "$OUT/bc7.status")" "0"

run wgpucart 3 lowpower WASMCART_WGPU_POWER=low-power
has   "WASMCART_WGPU_POWER reaches the adapter request"     lowpower ", low-power)"
has   "a core device where the adapter has one"             lowpower "core, low-power)"
run wgpucart 3 compatlevel WASMCART_WGPU_POWER=low-power WASMCART_WGPU_FEATURE_LEVEL=compatibility
has   "WASMCART_WGPU_FEATURE_LEVEL forces compatibility mode" compatlevel "compatibility, low-power)"

run wgpucart 8 novalidation WASMCART_WGPU_VALIDATION=0
has   "WASMCART_WGPU_VALIDATION=0 skips Dawn's validation"  novalidation "Dawn validation off"
check "without validation: triangle"                    "$(pixel novalidation 128 110 2>/dev/null)" "255,128,64"
check "without validation: compute result"              "$(pixel novalidation 2 2 2>/dev/null)" "42,0,255"

# A shot after the cart resized its surface: the host adopts the size the cart
# wrote into wc_info_t, so the frame is read (it used to never be written and
# the run had to be killed).
run wgpuedges 12 resized WASMCART_WGPU_FEATURE_LEVEL=compatibility
check "resized webgpu cart: shot is the new size"     "$(head -c 15 "$OUT/resized.ppm" 2>/dev/null | tr '\n' ' ')" "P6 160 120 255 "
check "resized webgpu cart: shot is the new frame"    "$(pixel resized 150 110 2>/dev/null)" "0,0,255"
check "resized webgpu cart: clean exit"               "$(cat "$OUT/resized.status")" "0"

# A lost device: the player stops the cart, says so and exits 4 by itself
# (the shot at frame 30 is never reached).
run wgpulost 30 lost
has   "lost device: the player says so"               lost "The GPU device was lost (destroyed"
check "lost device: exit status 4"                    "$(cat "$OUT/lost.status")" "4"

run dualgpu 3 dual
check "dual cart: WebGPU selected, green"              "$(pixel dual 64 48 2>/dev/null)" "0,255,0"
check "dual cart: clean exit"                          "$(cat "$OUT/dual.status")" "0"

run wasicart 30 wasi
check "wasi-sdk threaded cart: triangle"                 "$(pixel wasi 128 110 2>/dev/null)" "255,128,64"
check "wasi-sdk threaded cart: compute result"           "$(pixel wasi 2 2 2>/dev/null)" "42,0,255"
has   "wasi-sdk threaded cart: its workers run as threads" wasi "threads run as node workers"
check "wasi-sdk threaded cart: clean exit"               "$(cat "$OUT/wasi.status")" "0"

run dualgpu_bad 3 bad
has   "dual cart calling GL on WebGPU traps, naming the call" bad "called glClear, but this host selected WebGPU"

run wgpucart 3 nowgpu WASMCART_NO_WGPU=1
has   "WebGPU-only cart refused without WebGPU, with the reason" nowgpu "this cart is a WebGPU cart, but this host cannot provide WebGPU: WebGPU is disabled"

run dualgpu 3 dualgl WASMCART_NO_WGPU=1
has   "dual cart falls back to GL without WebGPU" dualgl "the cart also imports GL, so it runs on GL"

run gpuapi2 2 api2
has   "gpu_api 2 without WebGPU imports refused" api2 "declares gpu_api 2 (WebGPU) but imports no WebGPU functions"
run gpuapi3 2 api3
has   "gpu_api 3 refused" api3 "declares gpu_api 3, which this host does not support"
run wgpufake 2 fake
has   "unknown WebGPU function refused by name" fake "does not provide: wgpuDeviceDoesNotExistYet"

# Teardown under load, repeated: one exit in four used to crash.
crashes=0
k=0
while [ $k -lt 8 ]; do
  run wgpucart 4 loop
  [ "$(cat "$OUT/loop.status")" = "0" ] || crashes=$((crashes + 1))
  k=$((k + 1))
done
check "8 more runs exit cleanly" "$crashes" "0"

# A cart that requested a device of its own (wgpuedges), repeated: its device's
# wrapper outlives the cart and is finalized when Node's environment is freed
# at exit; that used to happen after dawn.node's own statics were gone and
# crashed about one exit in two.
crashes=0
k=0
while [ $k -lt 20 ]; do
  run wgpuedges 3 ownloop WASMCART_WGPU_FEATURE_LEVEL=compatibility
  [ "$(cat "$OUT/ownloop.status")" = "0" ] || crashes=$((crashes + 1))
  k=$((k + 1))
done
check "20 runs of a cart with its own device exit cleanly" "$crashes" "0"

rm -rf "$OUT"
[ $fail -eq 0 ] && echo "all wgpu checks passed"
exit $fail
