#!/bin/sh
# --debug-file: a running player follows a file of requests (README, "Debug
# requests while a cart runs"). test/dbgcart.wasc (test/dbgcart.c) is a GL
# cart with the debug mailbox: "add N" adds to its sum and replies "sum S";
# its bytes field `colour` is its clear colour.
#
#   1. requests in the file before the player starts are taken from its start:
#      field, cmd, shot, dump in order, each cmd answered before the next line
#   2. lines appended while it runs are taken; a line with no newline yet is
#      left until it is whole
#   3. a field larger than its file's bytes is cut and said so; an unknown
#      field and an unknown request are named in the log
#   control: the same requests file, the player without --debug-file. Nothing
#      is taken, so every check of step 1 must fail there
#
# GL carts run headless on SDL's offscreen driver.
#
# Run: sh test/debug_file_test.sh [path/to/wasmcart-run]
HERE="$(cd "$(dirname "$0")" && pwd)"
RUN="${1:-$HERE/../build/wasmcart-run}"
OUT="${TMPDIR:-/tmp}/wasmcart-debug-file-test.$$"
mkdir -p "$OUT"
pid=
trap 'kill -KILL $pid 2>/dev/null; rm -rf "$OUT"' EXIT
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy WASMCART_NO_WGPU=1
cp "$HERE/dbgcart.wasc" "$OUT/dbgcart.wasc"
printf '\020\310\060' > "$OUT/colour.bin"        # 16, 200, 48
printf '\001\002\003\004\005' > "$OUT/big.bin"   # two bytes more than the field

wait_for() { # FILE: up to 20 s; the player writes a dump in one go, a little settling covers it
  n=0
  while [ ! -s "$1" ] && [ $n -lt 200 ]; do sleep 0.1; n=$((n + 1)); done
  [ -s "$1" ] && sleep 0.2
}
wait_log() { # LOG TEXT: up to 20 s
  n=0
  while ! grep -q "$2" "$1" 2>/dev/null && [ $n -lt 200 ]; do sleep 0.1; n=$((n + 1)); done
  grep -q "$2" "$1" 2>/dev/null
}
field() { # DUMP NAME -> its JSON value
  node -e 'try { console.log(JSON.stringify(JSON.parse(require("fs").readFileSync(process.argv[1], "utf8"))[process.argv[2]])) } catch (e) { console.log("none") }' "$1" "$2"
}
pixel() { # PPM X Y -> "r,g,b"
  [ -f "$1" ] || { echo none; return; }
  node -e '
    const b = require("fs").readFileSync(process.argv[1]); let o = 0, t = [];
    while (t.length < 4) { let e = o; while (b[e] > 32) e++; t.push(b.slice(o, e).toString()); o = e + 1; }
    const w = +t[1], x = +process.argv[2], y = +process.argv[3];
    console.log([...b.slice(o + (y * w + x) * 3, o + (y * w + x) * 3 + 3)].join(","));
  ' "$1" "$2" "$3"
}
stop() { kill -INT $pid 2>/dev/null; n=0; while [ $n -lt 40 ] && kill -0 $pid 2>/dev/null; do sleep 0.25; n=$((n + 1)); done; kill -KILL $pid 2>/dev/null; wait $pid 2>/dev/null; pid=; }

# first DIR: the checks of step 1 on a run's files; prints each, returns how many failed
first() {
  d=$1; bad=0
  t() { if [ "$2" = "$3" ]; then echo "  ok    $1 ($2)"; else echo "  FAIL  $1: got $2, want $3"; bad=$((bad + 1)); fi; }
  g() { if grep -q "$2" "$d/run.log"; then echo "  ok    $1"; else echo "  FAIL  $1: no '$2' in the log"; bad=$((bad + 1)); fi; }
  g "the field's bytes went in" 'debug field colour <- 3 bytes'
  g "the first request was answered" 'debug reply 1: sum 5'
  g "the second request was answered" 'debug reply 2: sum 12'
  t "shot: the frame after the reply, drawn in the field's colour" "$(pixel "$d/a.ppm" 32 32)" "16,200,48"
  t "dump after 'cmd add 5' has its answer" "$(field "$d/a.json" sum)" "5"
  t "dump after 'cmd add 7' has its answer" "$(field "$d/b.json" sum)" "12"
  t "the field as the cart holds it" "$(field "$d/b.json" colour)" '"10c830"'
  return $bad
}
requests() { # DIR: step 1's requests
  printf '%s\n' "field colour $OUT/colour.bin" "cmd add 5" "shot $1/a.ppm" "dump $1/a.json" "cmd add 7" "dump $1/b.json"
}

fail=0
echo "--debug-file: requests in the file at start"
mkdir -p "$OUT/run"
requests "$OUT/run" > "$OUT/run/requests"
"$RUN" "$OUT/dbgcart.wasc" --fixed-step 16 --debug-file "$OUT/run/requests" > "$OUT/run/run.log" 2>&1 &
pid=$!
wait_for "$OUT/run/b.json" || { echo "*** FAIL no dump from the requests file"; fail=1; }
first "$OUT/run" || fail=1

echo "--debug-file: lines appended while the cart runs"
printf 'cmd add 100' >> "$OUT/run/requests"      # no newline yet
sleep 1
if grep -q 'debug reply 3' "$OUT/run/run.log"; then echo "  FAIL  a line with no newline was taken"; fail=1; else echo "  ok    a line with no newline waits"; fi
printf '\n%s\n' "dump $OUT/run/c.json" "frobnicate 1" "field nope $OUT/colour.bin" "field colour $OUT/big.bin" "cmd hello" "dump $OUT/run/d.json" >> "$OUT/run/requests"
wait_for "$OUT/run/d.json" || { echo "*** FAIL no dump from the appended lines"; fail=1; }
t() { if [ "$2" = "$3" ]; then echo "  ok    $1 ($2)"; else echo "  FAIL  $1: got $2, want $3"; fail=1; fi; }
g() { if grep -q "$2" "$OUT/run/run.log"; then echo "  ok    $1"; else echo "  FAIL  $1: no '$2' in the log"; fail=1; fi; }
t "the completed line was taken" "$(field "$OUT/run/c.json" sum)" "112"
g "its answer" 'debug reply 3: sum 112'
g "an unknown request is named" "unknown request 'frobnicate 1'"
g "an unknown field is named" 'no bytes field nope'
g "a file larger than its field is cut, and said so" 'big.bin is larger than the field colour (3 bytes): cut'
t "the field holds the file's first bytes" "$(field "$OUT/run/d.json" colour)" '"010203"'
g "a request the cart does not know still gets its reply" 'debug reply 4: unknown hello'
t "four requests answered" "$(field "$OUT/run/d.json" handled)" "4"
stop

echo "control: the same file, no --debug-file (every check must fail)"
mkdir -p "$OUT/ctl"
requests "$OUT/ctl" > "$OUT/ctl/requests"
"$RUN" "$OUT/dbgcart.wasc" --fixed-step 16 > "$OUT/ctl/run.log" 2>&1 &
pid=$!
wait_log "$OUT/ctl/run.log" 'GL imports registered' || { echo "*** FAIL the control run did not start"; fail=1; }
sleep 2
stop
first "$OUT/ctl" > "$OUT/ctl/checks"
nbad=$?
if [ $nbad = 7 ]; then echo "  ok    control: all 7 checks fail without --debug-file"; else echo "  FAIL  control: $nbad of 7 checks failed"; cat "$OUT/ctl/checks"; fail=1; fi

if [ $fail = 0 ]; then echo "all --debug-file checks passed"; else cat "$OUT"/*/run.log; echo "FAILED"; fi
exit $fail
