#!/bin/sh
# This package with quic-go and quinn on the other side, both ways, on 127.0.0.1; each
# time also through a network that loses, doubles and swaps packets. Needs Go and Rust.
#
#   KEEP=folder ./run.sh     the programs stay there, to be used again
#   BINX=another-binx ./run.sh
set -eu
cd "$(dirname "$0")"

binx=${BINX:-binx}
dir=$(mktemp -d)
keep=${KEEP:-$dir/keep}
mkdir -p "$keep"
target=${CARGO_TARGET_DIR:-$dir/target}
running=
trap 'for p in $running; do kill "$p" 2>/dev/null || true; done; rm -rf "$dir"' EXIT

$binx build side.bx -o "$keep/binx-side" >/dev/null
[ -x "$keep/go-side" ] || (cd go && nice go build -o "$keep/go-side" .)
[ -x "$keep/rust-side" ] || {
  (cd rust && nice cargo build -j2 --release --quiet --target-dir "$target")
  cp "$target/release/interop" "$keep/rust-side"
}
"$keep/binx-side" papers "$dir"
# ring, which rustls uses, only reads keys that have their public half with them.
for one in server client; do
  openssl ec -in "$dir/$one.key" -out "$dir/$one-ring.key" 2>/dev/null
done

serve() { # program port options
  p=$2
  case $1 in
  binx) exec "$keep/binx-side" serve "$2" "$dir" $3 ;;
  binx-web) exec "$keep/binx-side" serve-web "$2" "$dir" ;;
  go-web) exec "$keep/go-side" -port "$2" -cert "$dir/server.pem" -key "$dir/server.key" serve-web ;;
  rust-web) exec "$keep/rust-side" serve-web "port=$2" "cert=$dir/server.pem" "key=$dir/server-ring.key" ;;
  go) o=; for x in $3; do o="$o -$x"; done; [ "$3" != 2 ] || o="-version 2"
      exec "$keep/go-side" -port "$2" -cert "$dir/server.pem" -key "$dir/server.key" -ca "$dir/ca.pem" $o serve ;;
  rust) o=; for x in $3; do o="$o $x"; done
      exec "$keep/rust-side" serve "port=$2" "cert=$dir/server.pem" "key=$dir/server-ring.key" "ca=$dir/ca.pem" $o ;;
  esac
}

client() { # program port options
  case $1 in
  binx) "$keep/binx-side" client "$2" "$dir" $3 ;;
  # h3 has no answers before the answer, and no protocols of one's own.
  binx-web) "$keep/binx-side" web "$2" "$dir" $3 ;;
  go-web) "$keep/go-side" -port "$2" -ca "$dir/ca.pem" web ;;
  rust-web) "$keep/rust-side" web "port=$2" "ca=$dir/ca.pem" ;;
  go) o=; [ "$3" != 2 ] || o="-version 2"; [ "$3" != cert ] || o="-cert $dir/client.pem -key $dir/client.key"
      "$keep/go-side" -port "$2" -ca "$dir/ca.pem" $o ;;
  rust) o=; [ "$3" != 2 ] || o=version=2; [ "$3" != cert ] || o="cert=$dir/client.pem key=$dir/client-ring.key" 2>/dev/null
      "$keep/rust-side" "port=$2" "ca=$dir/ca.pem" $o ;;
  esac
}

wait_for() { # file
  n=0
  until grep -q ready "$1" 2>/dev/null; do
    n=$((n + 1)); [ $n -lt 100 ] || { echo "it doesn't start: $1"; cat "$1"; exit 1; }
    sleep 0.1
  done
}

port=${PORT:-21800}
all=$dir/all.txt
turn() { # client server name server-options client-options network
  case ${ONLY:-}$1 in web*-web) ;; web*) return 0 ;; esac
  port=$((port + 2))
  serve "$2" $port "$4" > "$dir/serve.txt" 2>&1 &
  a=$!; running="$running $a"
  wait_for "$dir/serve.txt"
  at=$port
  b=
  if [ "$6" = bad ]; then
    at=$((port + 1))
    "$keep/binx-side" relay $at $port bad > "$dir/relay.txt" 2>&1 &
    b=$!; running="$running $b"
    wait_for "$dir/relay.txt"
  fi
  echo "== $1 to $2: $3"
  client "$1" $at "$5" > "$dir/said.txt" 2>&1 || echo "FAILED: it stopped" >> "$dir/said.txt"
  cat "$dir/said.txt" >> "$all"
  grep -v "^ok" "$dir/said.txt" || true
  echo "   $(grep -c '^ok' "$dir/said.txt" || true) went well, $(grep -c FAILED "$dir/said.txt" || true) failed"
  kill $a $b 2>/dev/null || true
  wait $a $b 2>/dev/null || true
}

# ONLY=web tries only HTTP/3.
for other in ${OTHERS:-go rust}; do
  for pair in "binx $other" "$other binx"; do
    set -- $pair
    turn "$1" "$2" "plain" "" "" ""
    turn "$1" "$2" "every client proves its address" "retry" "" ""
    turn "$1" "$2" "certificates of clients" "ask" "cert" ""
    # quinn has no version 2.
    v=; [ "$2" != go ] || v=2
    [ "$other" = rust ] || turn "$1" "$2" "version 2" "$v" "2" ""
    turn "$1" "$2" "a bad network" "" "" bad
    few=; [ "$2" != rust ] || few=few
    turn "$1-web" "$2-web" "HTTP/3" "" "$few" ""
    turn "$1-web" "$2-web" "HTTP/3, a bad network" "" "$few" bad
  done
done
echo
echo "$(grep -c '^ok' "$all" || true) went well, $(grep -c FAILED "$all" || true) failed"
! grep -q FAILED "$all"
