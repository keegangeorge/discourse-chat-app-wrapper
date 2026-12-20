#!/bin/bash
# Build Linux release artifacts (.tar.gz + .AppImage) locally or in CI.
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ "$(uname -s)" != Linux ]]; then
  echo "Linux releases must be built on Linux." >&2
  exit 1
fi

raw_arch=$(uname -m)
case "$raw_arch" in
  x86_64)
    arch=x86_64
    appimage_arch=x86_64
    elf_machine=X86-64
    ;;
  aarch64|arm64)
    arch=arm64
    appimage_arch=aarch64
    elf_machine=AArch64
    ;;
  *)
    echo "Unsupported architecture: $raw_arch" >&2
    exit 1
    ;;
esac

version=$(node -p 'JSON.parse(require("fs").readFileSync("tinyjs.json","utf8")).version')
app_id=$(node -p 'JSON.parse(require("fs").readFileSync("tinyjs.json","utf8")).id')
app_title=$(node -p 'JSON.parse(require("fs").readFileSync("tinyjs.json","utf8")).title')
if [[ "${GITHUB_REF_TYPE:-}" == tag && "${GITHUB_REF_NAME}" != "v$version" ]]; then
  echo "Tag must match tinyjs.json: v$version" >&2
  exit 1
fi

npm test
sh scripts/test-native.sh
npm run build

# Verify shipped binaries before packaging.
for f in dist/discourse-chat dist/launcher; do
  readelf -h "$f" | grep -q "Machine:.*$elf_machine" || {
    echo "$f does not match expected ELF machine $elf_machine" >&2
    exit 1
  }
done

if [[ "${SKIP_ABI_CHECK:-0}" != 1 ]]; then
  fail=0
  for f in dist/discourse-chat dist/launcher; do
    for pair in "GLIBC 2.35" "GLIBCXX 3.4.30" "CXXABI 1.3.13"; do
      read -r prefix floor <<<"$pair"
      got=$(objdump -T "$f" | grep -oE "${prefix}_[0-9]+(\.[0-9]+)*" | sed "s/^${prefix}_//" | sort -uV || true)
      top=$(printf '%s\n%s\n' "$got" "$floor" | sed '/^$/d' | sort -uV | tail -1)
      if [[ "$top" != "$floor" ]]; then
        echo "$f requires ${prefix}_${top} — maximum allowed floor is ${prefix}_${floor}" >&2
        fail=1
      fi
    done
  done
  if [[ "$fail" -ne 0 ]]; then
    exit 1
  fi
fi

# Ensure unused optional libraries were not linked into the launcher.
needed=$(objdump -p dist/launcher | awk '/NEEDED/ { print $2 }')
for forbidden in libayatana-appindicator libappindicator libpipewire libXtst; do
  if printf '%s\n' "$needed" | grep -q "$forbidden"; then
    echo "Unexpected optional DT_NEEDED library in dist/launcher: $forbidden" >&2
    exit 1
  fi
done

echo "--- shipped ABI requirements ---"
for f in dist/discourse-chat dist/launcher; do
  echo "$f: $(objdump -T "$f" | grep -oE '(GLIBC|GLIBCXX|CXXABI)_[0-9.]+' | sort -uV | tr '\n' ' ')"
done

release_dir="dist/release-linux"
rm -rf "$release_dir"
mkdir -p "$release_dir"

# 1. Portable .tar.gz archive.
tarball_name="Discourse-Chat-$version-linux-$arch.tar.gz"
tar_stage=".build/tar-stage"
rm -rf "$tar_stage"
mkdir -p "$tar_stage/discourse-chat"
cp dist/discourse-chat dist/launcher dist/icon.png "$tar_stage/discourse-chat/"
chmod +x "$tar_stage/discourse-chat/discourse-chat" "$tar_stage/discourse-chat/launcher"
tar -czf "$release_dir/$tarball_name" -C "$tar_stage" discourse-chat

# 2. Self-contained AppImage (relies on system WebKitGTK 4.1 + GTK3).
sh scripts/setup-appimagetool.sh
appdir=".build/AppDir"
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin"
cp dist/discourse-chat dist/launcher dist/icon.png "$appdir/usr/bin/"
chmod +x "$appdir/usr/bin/discourse-chat" "$appdir/usr/bin/launcher"
cat > "$appdir/AppRun" <<'EOF'
#!/bin/sh
set -eu
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/discourse-chat" "$@"
EOF
chmod +x "$appdir/AppRun"
cat > "$appdir/$app_id.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=$app_title
Exec=discourse-chat %u
Icon=$app_id
Terminal=false
Categories=Network;Chat;InstantMessaging;
StartupWMClass=$app_id
EOF
cp assets/discourse-chat.png "$appdir/$app_id.png"
ln -sf "$app_id.png" "$appdir/.DirIcon"

appimage_name="Discourse-Chat-$version-linux-$arch.AppImage"
APPIMAGE_EXTRACT_AND_RUN=1 ARCH="$appimage_arch" \
  ".runtime/appimagetool/1.9.1/appimagetool-$appimage_arch.AppImage" \
  --no-appstream "$appdir" "$release_dir/$appimage_name"
chmod +x "$release_dir/$appimage_name"

# 3. Headless Xvfb smoke verification (driver, extracted tarball, and AppImage).
run_smoke() {
  if [[ -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ]]; then
    node scripts/smoke-linux.mjs "$@"
  elif command -v dbus-run-session >/dev/null 2>&1 && command -v xvfb-run >/dev/null 2>&1; then
    dbus-run-session -- xvfb-run -a node scripts/smoke-linux.mjs "$@"
  else
    xvfb-run -a node scripts/smoke-linux.mjs "$@"
  fi
}

if [[ -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ]] || command -v xvfb-run >/dev/null 2>&1; then
  run_smoke
  extract_dir=$(mktemp -d)
  trap 'rm -rf "$extract_dir"' EXIT
  tar -xzf "$release_dir/$tarball_name" -C "$extract_dir"
  run_smoke --binary "$extract_dir/discourse-chat/discourse-chat"
  run_smoke --binary "$release_dir/$appimage_name"
elif [[ "${CI:-}" == true ]]; then
  echo "CI requires xvfb-run (or a live display) to smoke-test Linux release artifacts." >&2
  exit 1
else
  echo "Skipping GUI smoke tests (neither DISPLAY/WAYLAND_DISPLAY nor xvfb-run is available)." >&2
fi

(
  cd "$release_dir"
  LC_ALL=C sha256sum "$tarball_name" "$appimage_name" > "SHA256SUMS-$arch"
)
echo "Linux release prepared in $release_dir; nothing has been published."
