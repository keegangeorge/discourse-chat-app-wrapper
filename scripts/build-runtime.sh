#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
# This app adds native session operations (and Sparkle on macOS) to TinyJS.
# Keep the patch reproducible rather than relying on a locally modified binary.

os=$(uname -s)
case "$os" in
  Darwin) platform=macos ;;
  Linux) platform=linux ;;
  *)
    echo "Unsupported operating system: $os (expected Darwin or Linux)." >&2
    exit 1
    ;;
esac

sha256_hash() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum | cut -d ' ' -f 1
  else
    shasum -a 256 | cut -d ' ' -f 1
  fi
}

sha256_check_stdin() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum -c -
  else
    shasum -a 256 -c -
  fi
}

# Keep in sync with version in scripts/setup-runtime.sh.
tinyjs_version=v0.83.2
source_checksum=eed1addfed3bfa1d1876d086798eb490a4fc37b479ed3e2d34ca11edab3843c2
chat_runtime_dir=.runtime/chat-patch/source

# The launcher patched here must match the runtime (bridge.js) it runs with.
installed_version=$(cat .runtime/VERSION 2>/dev/null || echo none)
if [ "$installed_version" != "$tinyjs_version" ]; then
  echo "TinyJS runtime is $installed_version, but this app needs $tinyjs_version. Run: npm run setup" >&2
  exit 1
fi

ensure_source() {
  # Patched sources from another TinyJS version can't be reused.
  if [ "$(cat "$chat_runtime_dir/.tinyjs-version" 2>/dev/null)" != "$tinyjs_version" ]; then
    rm -rf "$chat_runtime_dir"
  fi
  target_cc="$chat_runtime_dir/native/launcher-$platform.cc"
  target_orig="$target_cc.original"
  if [ ! -f "$target_orig" ]; then
    if [ ! -f "$target_cc" ]; then
      mkdir -p "$chat_runtime_dir"
      curl -fL --retry 3 https://codeload.github.com/tarwin/tinyjsapp/tar.gz/refs/tags/$tinyjs_version -o .runtime/chat-patch/source.tar.gz
      printf '%s  .runtime/chat-patch/source.tar.gz\n' "$source_checksum" | sha256_check_stdin
      tar -xzf .runtime/chat-patch/source.tar.gz -C "$chat_runtime_dir" --strip-components=1
      rm -f .runtime/chat-patch/source.tar.gz
      printf '%s\n' "$tinyjs_version" > "$chat_runtime_dir/.tinyjs-version"
    fi
    cp "$target_cc" "$target_orig"
  fi
}

if [ "$platform" = macos ]; then
  sh scripts/setup-sparkle.sh
  chat_runtime_hash=$(
    {
      printf '%s\n' "$platform"
      cat native/chat-session.inc native/chat-updater.inc native/chat-webview.inc scripts/setup-sparkle.sh scripts/patch-runtime.py scripts/build-runtime.sh
    } | sha256_hash
  )
  if [ -f .runtime/native/launcher-macos ] &&
     [ -f .runtime/chat-patch/hash ] &&
     [ "$(cat .runtime/chat-patch/hash)" = "$chat_runtime_hash" ] &&
     grep -q 'chatSession(origin' .runtime/runtime/bridge.js &&
     grep -q 'chatResetUndo()' .runtime/runtime/bridge.js &&
     grep -q "!tjs.exePath.startsWith('/usr/')" .runtime/runtime/bridge.js; then
    exit 0
  fi
  ensure_source
  cp "$chat_runtime_dir/native/launcher-macos.cc.original" "$chat_runtime_dir/native/launcher-macos.cc"
  cp native/chat-session.inc native/chat-updater.inc native/chat-webview.inc "$chat_runtime_dir/native/"
  python3 scripts/patch-runtime.py --platform macos "$chat_runtime_dir/native/launcher-macos.cc"
  mkdir -p "$chat_runtime_dir/runtime"
  cp .runtime/runtime/tiny.js "$chat_runtime_dir/runtime/tiny.js"
  sh "$chat_runtime_dir/native/gen-client.sh"
  c++ -std=c++17 -x objective-c++ -mmacosx-version-min=14.0 -arch "$(uname -m)" \
    -F .runtime/sparkle/2.10.0 -isystem "$chat_runtime_dir/native/include" "$chat_runtime_dir/native/launcher-macos.cc" \
    -o .runtime/chat-patch/launcher \
    -framework WebKit -framework AppKit -framework Carbon -framework UserNotifications \
    -framework AVFoundation -framework ServiceManagement -framework IOKit -framework Quartz \
    -framework Vision -framework QuickLookThumbnailing -framework Security \
    -framework LocalAuthentication -framework MediaPlayer -framework CoreMedia \
    -framework CoreWLAN -framework CoreAudio -framework CoreLocation -framework AudioToolbox -framework UniformTypeIdentifiers \
    -weak_framework ScreenCaptureKit -ldl
  cp .runtime/chat-patch/launcher .runtime/native/launcher-macos
  codesign --force --sign - .runtime/native/launcher-macos
  printf '%s\n' "$chat_runtime_hash" > .runtime/chat-patch/hash
  exit 0
fi

# Linux build (minimal portable dependencies: GTK3 + WebKitGTK 4.1, optional X11).
for pkg in gtk+-3.0 webkit2gtk-4.1; do
  if ! pkg-config --exists "$pkg" 2>/dev/null; then
    echo "Missing required Linux development package: $pkg" >&2
    echo "Debian/Ubuntu: sudo apt-get install build-essential pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev libx11-dev" >&2
    exit 1
  fi
done

chat_runtime_hash=$(
  {
    printf '%s\n' "$platform"
    cat native/chat-session-linux.inc scripts/patch-runtime.py scripts/build-runtime.sh
  } | sha256_hash
)
if [ -f .runtime/native/launcher-linux ] &&
   [ -f .runtime/chat-patch/hash ] &&
   [ "$(cat .runtime/chat-patch/hash)" = "$chat_runtime_hash" ] &&
   grep -q 'chatSession(origin' .runtime/runtime/bridge.js &&
   grep -q 'chatResetUndo()' .runtime/runtime/bridge.js &&
   grep -q "!tjs.exePath.startsWith('/usr/')" .runtime/runtime/bridge.js; then
  exit 0
fi
ensure_source
cp "$chat_runtime_dir/native/launcher-linux.cc.original" "$chat_runtime_dir/native/launcher-linux.cc"
cp native/chat-session-linux.inc "$chat_runtime_dir/native/"
python3 scripts/patch-runtime.py --platform linux "$chat_runtime_dir/native/launcher-linux.cc"
mkdir -p "$chat_runtime_dir/runtime"
cp .runtime/runtime/tiny.js "$chat_runtime_dir/runtime/tiny.js"
sh "$chat_runtime_dir/native/gen-client.sh"
# Deliberately omit unused optional AppIndicator/PipeWire/XTest libs so shipped
# Linux binaries do not carry DT_NEEDED entries for libraries this app does not use.
x11_pkg=""
if pkg-config --exists x11 2>/dev/null; then
  x11_pkg="x11"
fi
# shellcheck disable=SC2046
c++ -std=c++17 -O2 -isystem "$chat_runtime_dir/native/include" \
  "$chat_runtime_dir/native/launcher-linux.cc" \
  -o .runtime/chat-patch/launcher \
  $(pkg-config --cflags --libs gtk+-3.0 webkit2gtk-4.1 $x11_pkg) -ldl
cp .runtime/chat-patch/launcher .runtime/native/launcher-linux
chmod +x .runtime/native/launcher-linux
printf '%s\n' "$chat_runtime_hash" > .runtime/chat-patch/hash
