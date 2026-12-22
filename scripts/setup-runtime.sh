#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

os=$(uname -s)
case "$os" in
  Darwin) platform=macos ;;
  Linux) platform=linux ;;
  *)
    echo "Unsupported operating system: $os (expected Darwin or Linux)." >&2
    exit 1
    ;;
esac

if [ "$platform" = linux ]; then
  missing=""
  for cmd in c++ pkg-config python3 curl tar; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
      missing="$missing $cmd"
    fi
  done
  if [ -n "$missing" ]; then
    echo "Missing required Linux build tools:$missing" >&2
    echo "Debian/Ubuntu: sudo apt-get install build-essential pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev libx11-dev python3 curl" >&2
    echo "Fedora:        sudo dnf install gcc-c++ pkgconf-pkg-config gtk3-devel webkit2gtk4.1-devel libX11-devel python3 curl" >&2
    echo "Arch:          sudo pacman -S base-devel pkgconf gtk3 webkit2gtk-4.1 libx11 python curl" >&2
    exit 1
  fi
  for pkg in gtk+-3.0 webkit2gtk-4.1; do
    if ! pkg-config --exists "$pkg" 2>/dev/null; then
      echo "Missing required Linux development package: $pkg" >&2
      echo "Debian/Ubuntu: sudo apt-get install build-essential pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev libx11-dev" >&2
      echo "Fedora:        sudo dnf install gcc-c++ pkgconf-pkg-config gtk3-devel webkit2gtk4.1-devel libX11-devel" >&2
      echo "Arch:          sudo pacman -S base-devel pkgconf gtk3 webkit2gtk-4.1 libx11" >&2
      exit 1
    fi
  done
fi

# Keep in sync with tinyjs_version in scripts/build-runtime.sh.
version=v0.83.2
if [ -x .runtime/tinyjs ] && [ "$(cat .runtime/VERSION 2>/dev/null)" = "$version" ]; then
  sh scripts/build-runtime.sh
  exec ./.runtime/tinyjs version
fi
raw_arch=$(uname -m)
case "$raw_arch" in
  arm64|aarch64) arch=arm64 ;;
  x86_64) arch=x86_64 ;;
  *) echo "Unsupported architecture: $raw_arch" >&2; exit 1 ;;
esac

sha256_check() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum -c "$1"
  else
    shasum -a 256 -c "$1"
  fi
}

asset="tinyjs-$platform-$arch.tar.gz"
base="https://github.com/tarwin/tinyjsapp/releases/download/$version"
download_dir=$(mktemp -d)
trap 'rm -rf "$download_dir"' EXIT
curl -fL --retry 3 "$base/$asset" -o "$download_dir/$asset"
curl -fL --retry 3 "$base/checksums.txt" -o "$download_dir/checksums.txt"
(
  cd "$download_dir"
  awk -v name="$asset" '$2 == name {print}' checksums.txt > selected-checksum.txt
  test -s selected-checksum.txt
  sha256_check selected-checksum.txt
)
mkdir -p .runtime
# Replace an older runtime wholesale so no files from it survive the upgrade.
for entry in $(tar -tzf "$download_dir/$asset" | cut -d / -f 2 | sort -u); do
  if [ -n "$entry" ]; then rm -rf ".runtime/$entry"; fi
done
tar -xzf "$download_dir/$asset" -C .runtime --strip-components 1
./.runtime/tinyjs version

sh scripts/build-runtime.sh
