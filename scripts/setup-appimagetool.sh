#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

version=1.9.1
raw_arch=$(uname -m)
case "$raw_arch" in
  x86_64)
    appimage_arch=x86_64
    checksum=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
    ;;
  aarch64|arm64)
    appimage_arch=aarch64
    checksum=f0837e7448a0c1e4e650a93bb3e85802546e60654ef287576f46c71c126a9158
    ;;
  *)
    echo "Unsupported architecture for appimagetool: $raw_arch" >&2
    exit 1
    ;;
esac

tool_dir=".runtime/appimagetool/$version"
tool_name="appimagetool-$appimage_arch.AppImage"
tool_path="$tool_dir/$tool_name"
marker="$tool_dir/.verified-$appimage_arch"

if [ -x "$tool_path" ] && [ -f "$marker" ] && [ "$(cat "$marker")" = "$checksum" ]; then
  exit 0
fi

sha256_check_stdin() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum -c -
  else
    shasum -a 256 -c -
  fi
}

mkdir -p "$tool_dir"
staging=$(mktemp -d "$tool_dir/download.XXXXXX")
trap 'rm -rf "$staging"' EXIT
curl -fL --retry 3 \
  "https://github.com/AppImage/appimagetool/releases/download/$version/$tool_name" \
  -o "$staging/$tool_name"
printf '%s  %s\n' "$checksum" "$staging/$tool_name" | sha256_check_stdin
chmod +x "$staging/$tool_name"
mv "$staging/$tool_name" "$tool_path"
printf '%s\n' "$checksum" > "$marker"
