#!/bin/sh
# scripts/wgpu-js.cmake: the WebGPU host's JavaScript into a build's wgpu/, and
# a failed build when a file it imports is not there. (CMakeLists.txt listed
# the files by name until host.js gained an import the list did not have: the
# build succeeded and the player ran dual carts on GL.)
#
# A made-up src/wgpu (host.js importing ./part.js, ./glue.mjs through a dynamic
# import, and ../cartMemory.js):
#   1. every script is copied, cartMemory.js beside src/wgpu, and it succeeds
#   2. a script gone from the source is removed from the build
#   control: part.js missing from the source. It must fail and name both the
#      importing file and ./part.js; the same for ../cartMemory.js
# With a build directory as the argument, that build's own wgpu/ is checked
# too: every relative import in it names a file that is there.
#
# Needs cmake only (no player, no GPU).
# Run: sh test/wgpu_js_test.sh [build directory]
HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/../scripts/wgpu-js.cmake"
OUT="${TMPDIR:-/tmp}/wasmcart-wgpu-js-test.$$"
trap 'rm -rf "$OUT"' EXIT
fail=0
ok()  { echo "  ok    $1"; }
bad() { echo "*** FAIL $1"; fail=1; }

mk() { # a source tree in $OUT/$1
  mkdir -p "$OUT/$1/src/wgpu"
  cat > "$OUT/$1/src/wgpu/host.js" <<'JS'
import { part } from './part.js';
import { createCartAllocator } from "../cartMemory.js";
import fs from 'node:fs';
export const glue = () => import('./glue.mjs');
JS
  echo "export const part = 1;" > "$OUT/$1/src/wgpu/part.js"
  echo "export default 1;" > "$OUT/$1/src/wgpu/glue.mjs"
  echo "export const createCartAllocator = () => 0;" > "$OUT/$1/src/cartMemory.js"
}
copy() { cmake "-DSRC=$OUT/$1/src/wgpu" "-DOUT=$OUT/$1/out" -P "$SCRIPT" > "$OUT/$1.log" 2>&1; }

echo "wgpu-js.cmake: a whole source"
mk whole
if copy whole; then ok "succeeds"; else bad "a whole source failed: $(cat "$OUT/whole.log")"; fi
for f in src/wgpu/host.js src/wgpu/part.js src/wgpu/glue.mjs src/cartMemory.js; do
  if cmp -s "$OUT/whole/$f" "$OUT/whole/out/$f"; then ok "copied $f"; else bad "$f was not copied"; fi
done
echo "export const extra = 1;" > "$OUT/whole/src/wgpu/extra.js"
copy whole
[ -f "$OUT/whole/out/src/wgpu/extra.js" ] && ok "a new script is copied without being listed anywhere" || bad "a new script was not copied"
rm "$OUT/whole/src/wgpu/extra.js"
copy whole
[ ! -f "$OUT/whole/out/src/wgpu/extra.js" ] && ok "a script gone from the source is removed from the build" || bad "a stale script stayed in the build"

echo "control: a file host.js imports is missing (must fail and name it)"
mk nopart
rm "$OUT/nopart/src/wgpu/part.js"
if copy nopart; then bad "succeeded without part.js"; else ok "fails without part.js"; fi
if grep -q 'wgpu/src/wgpu/host.js imports ./part.js, which is not in the build' "$OUT/nopart.log"; then ok "names the file and its importer"; else bad "did not name ./part.js: $(cat "$OUT/nopart.log")"; fi
mk noglue
rm "$OUT/noglue/src/wgpu/glue.mjs"
if copy noglue; then bad "succeeded without glue.mjs"; else ok "fails without glue.mjs (a dynamic import)"; fi
mk nomem
rm "$OUT/nomem/src/cartMemory.js"
if copy nomem; then bad "succeeded without cartMemory.js"; else ok "fails without ../cartMemory.js"; fi
if grep -q 'imports ../cartMemory.js, which is not in the build' "$OUT/nomem.log"; then ok "names ../cartMemory.js"; else bad "did not name ../cartMemory.js: $(cat "$OUT/nomem.log")"; fi
mkdir -p "$OUT/empty/src/wgpu"
if copy empty; then bad "succeeded on a directory with no host.js"; else ok "fails on a directory with no host.js"; fi

if [ -n "$1" ]; then
  echo "the build's own wgpu/ ($1/wgpu)"
  if [ ! -f "$1/wgpu/src/wgpu/host.js" ]; then bad "$1/wgpu/src/wgpu/host.js is missing: configure with WASMCART_WGPU_JS_DIR and NATIVE_DAWN_DIR"
  else
    mkdir -p "$OUT/built"
    if cmake "-DSRC=$1/wgpu/src/wgpu" "-DOUT=$OUT/built" -P "$SCRIPT" > "$OUT/built.log" 2>&1; then ok "every relative import in it names a file that is there"; else bad "the build's wgpu/ is incomplete: $(cat "$OUT/built.log")"; fi
    for f in wgpu_bridge.cjs dawn.node package.json; do
      [ -f "$1/wgpu/$f" ] && ok "has $f" || bad "$1/wgpu/$f is missing"
    done
  fi
fi

if [ $fail = 0 ]; then echo "all wgpu-js checks passed"; else echo "FAILED"; fi
exit $fail
