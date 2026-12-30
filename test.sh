#!/bin/sh
# Runs the package's tests with coverage: ./test.sh [binx test arguments]
#
# Every line must run (100%). They use ports 21000 to 21199 and only this computer's own
# address; ALL_ADDRESSES=1 also tries a server that the network can reach.
set -eu
cd "$(dirname "$0")"

# No test may read what the person who runs them has at home: they get an empty folder.
BINX_HOME="${BINX_HOME:-$HOME/.binx}"
export BINX_HOME
HOME="$(mktemp -d)"
export HOME
trap 'rm -rf "$HOME"' EXIT

binx test tests --coverage --min 100 --timeout 120 "$@"
