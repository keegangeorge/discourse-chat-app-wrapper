#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

case "$(uname -s)" in
  Darwin) exec sh scripts/build-macos.sh "$@" ;;
  Linux) exec sh scripts/build-linux.sh "$@" ;;
  *)
    echo "Unsupported operating system: $(uname -s) (expected Darwin or Linux)." >&2
    exit 1
    ;;
esac
