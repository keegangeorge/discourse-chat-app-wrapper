#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p .build

case "$(uname -s)" in
  Darwin)
    c++ -std=c++17 -mmacosx-version-min=14.0 test/native-session.mm -framework AppKit -framework WebKit -o .build/test-native-session
    c++ -std=c++17 -mmacosx-version-min=14.0 test/native-webview.mm -framework AppKit -framework WebKit -o .build/test-native-webview
    .build/test-native-session
    .build/test-native-webview
    ;;
  Linux)
    # shellcheck disable=SC2046
    c++ -std=c++17 test/native-session-linux.cc \
      $(pkg-config --cflags --libs gtk+-3.0 webkit2gtk-4.1) \
      -o .build/test-native-session-linux
    .build/test-native-session-linux
    ;;
  *)
    echo "Unsupported operating system: $(uname -s)" >&2
    exit 1
    ;;
esac
