#!/bin/sh
# The same works with this package, quinn (with h3) and quic-go (with http3), each its own
# client and server, on 127.0.0.1: one program after the other, five turns; the best and
# the middle of each. Needs Go, Rust, a C compiler and python3, and about ten minutes.
#
#   TURNS=3 WORKS="one requests" ./run.sh     a part of it
#   PROGRAMS="binx tuned" ./run.sh
#   BINX=another-binx ./run.sh                with another compiler
#   KEEP=folder ./run.sh                      programs and results stay there
#
# "binx" is the package as it comes. "tuned" is the same program built with
# `--profile rust --unchecked`, with `fast: true` and wide windows (see speed.bx).
set -eu
cd "$(dirname "$0")"

binx=${BINX:-binx}
turns=${TURNS:-5}
works=${WORKS:-one many connect requests hold}
programs=${PROGRAMS:-binx tuned rust go}
port=${PORT:-21700}
dir=$(mktemp -d)
keep=${KEEP:-$dir/keep}
mkdir -p "$keep"
target=${CARGO_TARGET_DIR:-$dir/target}
serve=
trap '[ -z "$serve" ] || kill "$serve" 2>/dev/null; rm -rf "$dir"' EXIT

$binx build speed.bx -o "$keep/binx" >/dev/null
$binx build --profile rust --unchecked speed.bx -o "$keep/tuned" >/dev/null
[ -x "$keep/go" ] || (cd go && nice go build -o "$keep/go" .)
[ -x "$keep/rust" ] || {
  (cd rust && nice cargo build -j2 --release --quiet --target-dir "$target")
  cp "$target/release/quicbench" "$keep/rust"
}
[ -z "${ONLY_BUILD:-}" ] || exit 0
"$keep/binx" papers "$dir"

wait_for() { # word file
  n=0
  until grep -q "$1" "$2" 2>/dev/null; do
    n=$((n + 1)); [ $n -lt 300 ] || { echo "it doesn't start"; cat "$2"; exit 1; }
    sleep 0.05
  done
}

kb() { ps -o rss= -p "$1" | tr -d ' '; }

once() { # program work
  case $1 in tuned) TUNED=1; export TUNED ;; *) unset TUNED ;; esac
  "$keep/$1" serve "$port" "$dir" > "$dir/serve.txt" 2>&1 &
  serve=$!
  wait_for ready "$dir/serve.txt"
  if [ "$2" = hold ]; then
    # What 500 quiet connections add to the server's memory, in KB for each.
    before=$(kb $serve)
    "$keep/$1" hold "$port" "$dir" > "$dir/hold.txt" 2>&1 &
    held=$!
    wait_for held "$dir/hold.txt"
    sleep 1
    after=$(kb $serve)
    kill $held 2>/dev/null || true
    wait $held 2>/dev/null || true
    took=$(((after - before) * 1000 / 500))
  else
    took=$(perl -e 'alarm 60; exec @ARGV' "$keep/$1" "$2" "$port" "$dir" 2>"$dir/said") || took="failed $(tail -1 "$dir/said")"
  fi
  kill $serve 2>/dev/null || true
  wait $serve 2>/dev/null || true
  serve=
  port=$((port + 2))
  echo "$2|$1|$took" >> "$keep/all.txt"
}

rm -f "$keep/all.txt"
uptime
turn=0
while [ $turn -lt "$turns" ]; do
  for work in $works; do
    for program in $programs; do
      once "$program" "$work"
    done
  done
  turn=$((turn + 1))
done
uptime
python3 table.py "$keep/all.txt"
