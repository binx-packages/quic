#!/bin/sh
# Runs the package's tests with coverage: ./test.sh [binx test arguments]
#
# Every line must run (100%). The tests against OpenSSH skip themselves where it isn't
# installed; it's said here, because a test that passes shows nothing that it prints.
set -eu
cd "$(dirname "$0")"

# No test may talk to the agent of the person who runs them, or read what is in ~/.ssh:
# they get an empty home folder.
unset SSH_AUTH_SOCK
BINX_HOME="${BINX_HOME:-$HOME/.binx}"
export BINX_HOME
HOME="$(mktemp -d)"
export HOME
trap 'rm -rf "$HOME"' EXIT

for one in /usr/bin/ssh /usr/bin/sftp /usr/bin/ssh-keygen /usr/sbin/sshd; do
  if [ ! -x "$one" ] || [ "${BINX_SSH_WITHOUT_OPENSSH:-}" = 1 ]; then
    echo "SKIPPED: the tests against OpenSSH ($one isn't here, or BINX_SSH_WITHOUT_OPENSSH is 1)"
    break
  fi
done

binx test tests --coverage --min 100 --timeout 120 "$@"
