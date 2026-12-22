#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
sh scripts/build-runtime.sh
mkdir -p .e2e
rm -rf .e2e/native
mkdir -p .e2e/native
cp -R .runtime/chat-patch/source/native/. .e2e/native/

case "$(uname -s)" in
  Darwin)
    # Patch only a disposable COPY. Every test window uses an ephemeral WK data store.
    python3 - <<'PY'
from pathlib import Path
p = Path('.e2e/native/include/webview/detail/backends/cocoa_webkit.hh')
s = p.read_text()
needle = 'auto config{objc::autorelease(WKWebViewConfiguration_new())};'
assert s.count(needle) == 1
s = s.replace(needle, needle + '''
    objc::msg_send<void>(config, objc::selector("setWebsiteDataStore:"),
      objc::msg_send<id>(objc::get_class("WKWebsiteDataStore"), objc::selector("nonPersistentDataStore")));
''')
p.write_text(s)
PY
    c++ -std=c++17 -x objective-c++ -mmacosx-version-min=14.0 -arch "$(uname -m)" \
      -F .runtime/sparkle/2.10.0 -isystem .e2e/native/include .e2e/native/launcher-macos.cc -o .e2e/launcher \
      -framework WebKit -framework AppKit -framework Carbon -framework UserNotifications \
      -framework AVFoundation -framework ServiceManagement -framework IOKit -framework Quartz \
      -framework Vision -framework QuickLookThumbnailing -framework Security \
      -framework LocalAuthentication -framework MediaPlayer -framework CoreMedia \
      -framework CoreWLAN -framework CoreAudio -framework CoreLocation -framework AudioToolbox -framework UniformTypeIdentifiers \
      -weak_framework ScreenCaptureKit -ldl
    codesign --force --sign - .e2e/launcher
    ;;
  Linux)
    # Patch only a disposable COPY. Every test window uses an ephemeral WebKitWebContext.
    python3 - <<'PY'
from pathlib import Path
p = Path('.e2e/native/launcher-linux.cc')
s = p.read_text()
ctx_anchor = 'static WebKitWebContext* web_ctx() {'
assert s.count(ctx_anchor) == 1
s = s.replace(ctx_anchor, ctx_anchor + '''
  static WebKitWebContext* e2e_ctx = webkit_web_context_new_ephemeral();
  return e2e_ctx;''')
p.write_text(s)
PY
    x11_pkg=""
    if pkg-config --exists x11 2>/dev/null; then
      x11_pkg="x11"
    fi
    # shellcheck disable=SC2046
    c++ -std=c++17 -O2 -isystem .e2e/native/include .e2e/native/launcher-linux.cc -o .e2e/launcher \
      $(pkg-config --cflags --libs gtk+-3.0 webkit2gtk-4.1 $x11_pkg) -ldl
    chmod +x .e2e/launcher
    ;;
  *)
    echo "Unsupported operating system: $(uname -s)" >&2
    exit 1
    ;;
esac
