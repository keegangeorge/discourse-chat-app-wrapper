#!/bin/bash
# Build Linux release artifacts (.tar.gz, .AppImage, .deb, .rpm) locally or in CI.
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
    deb_arch=amd64
    rpm_arch=x86_64
    elf_machine=X86-64
    ;;
  aarch64|arm64)
    arch=arm64
    appimage_arch=aarch64
    deb_arch=arm64
    rpm_arch=aarch64
    elf_machine=AArch64
    ;;
  *)
    echo "Unsupported architecture: $raw_arch" >&2
    exit 1
    ;;
esac

if ! command -v rpmbuild >/dev/null 2>&1; then
  echo "Missing rpmbuild (needed to build the .rpm package)." >&2
  echo "Debian/Ubuntu: sudo apt-get install rpm" >&2
  exit 1
fi

if ! command -v dpkg-deb >/dev/null 2>&1; then
  echo "Missing dpkg-deb (needed to build the .deb package)." >&2
  exit 1
fi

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
chmod 755 "$tar_stage/discourse-chat/discourse-chat" "$tar_stage/discourse-chat/launcher"
chmod 644 "$tar_stage/discourse-chat/icon.png"
tar -czf "$release_dir/$tarball_name" -C "$tar_stage" discourse-chat

# 2. Self-contained AppImage (relies on system WebKitGTK 4.1 + GTK3).
sh scripts/setup-appimagetool.sh
appdir=".build/AppDir"
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin"
cp dist/discourse-chat dist/launcher dist/icon.png "$appdir/usr/bin/"
chmod 755 "$appdir/usr/bin/discourse-chat" "$appdir/usr/bin/launcher"
chmod 644 "$appdir/usr/bin/icon.png"
cat > "$appdir/AppRun" <<'EOF'
#!/bin/sh
set -eu
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/discourse-chat" "$@"
EOF
chmod 755 "$appdir/AppRun"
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
chmod 755 "$release_dir/$appimage_name"

# Shared /usr tree for system packages (.deb and .rpm).
stage_pkg_usr() {
  local dest="$1"
  mkdir -p \
    "$dest/usr/lib/discourse-chat" \
    "$dest/usr/bin" \
    "$dest/usr/share/applications" \
    "$dest/usr/share/pixmaps" \
    "$dest/usr/share/icons/hicolor/scalable/apps"
  install -m 755 dist/discourse-chat "$dest/usr/lib/discourse-chat/discourse-chat"
  install -m 755 dist/launcher "$dest/usr/lib/discourse-chat/launcher"
  install -m 644 dist/icon.png "$dest/usr/lib/discourse-chat/icon.png"
  cat > "$dest/usr/bin/discourse-chat" <<'EOF'
#!/bin/sh
exec /usr/lib/discourse-chat/discourse-chat "$@"
EOF
  chmod 755 "$dest/usr/bin/discourse-chat"
  cat > "$dest/usr/share/applications/$app_id.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=$app_title
Comment=Dedicated desktop chat app for Discourse communities
Exec=/usr/lib/discourse-chat/discourse-chat %u
Icon=$app_id
Terminal=false
Categories=Network;Chat;InstantMessaging;
StartupWMClass=$app_id
EOF
  chmod 644 "$dest/usr/share/applications/$app_id.desktop"
  install -m 644 assets/discourse-chat.png "$dest/usr/share/pixmaps/$app_id.png"
  install -m 644 assets/discourse-chat.svg "$dest/usr/share/icons/hicolor/scalable/apps/$app_id.svg"
}

# 3. Debian/Ubuntu .deb package (reuses existing system GTK 3 / WebKitGTK 4.1).
deb_name="Discourse-Chat-$version-linux-$arch.deb"
deb_stage=".build/deb-stage"
rm -rf "$deb_stage"
mkdir -p "$deb_stage/DEBIAN"
chmod 755 "$deb_stage" "$deb_stage/DEBIAN"
stage_pkg_usr "$deb_stage"
installed_kb=$(du -sk "$deb_stage/usr" | awk '{print $1}')
cat > "$deb_stage/DEBIAN/control" <<EOF
Package: discourse-chat
Version: $version
Section: net
Priority: optional
Architecture: $deb_arch
Installed-Size: $installed_kb
Maintainer: Penar Musaraj <pmusaraj@gmail.com>
Homepage: https://github.com/pmusaraj/discourse-chat-app-wrapper
Depends: libgtk-3-0t64 | libgtk-3-0, libwebkit2gtk-4.1-0, libsoup-3.0-0, libx11-6
Description: Dedicated desktop chat app for Discourse communities
 Discourse Chat App is a lightweight native webview app for one Discourse
 chat site at a time, with browser-based authentication, isolated sessions,
 and desktop notifications.
EOF
chmod 644 "$deb_stage/DEBIAN/control"
for hook in postinst postrm; do
  cat > "$deb_stage/DEBIAN/$hook" <<'EOF'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
EOF
  chmod 755 "$deb_stage/DEBIAN/$hook"
done
dpkg-deb --root-owner-group --build "$deb_stage" "$release_dir/$deb_name"

deb_depends=$(dpkg-deb -f "$release_dir/$deb_name" Depends)
echo "--- .deb Depends: $deb_depends ---"
printf '%s\n' "$deb_depends" | grep -q 'libgtk-3-0t64 | libgtk-3-0'
printf '%s\n' "$deb_depends" | grep -q 'libwebkit2gtk-4.1-0'
deb_contents=$(dpkg-deb -c "$release_dir/$deb_name")
printf '%s\n' "$deb_contents" | grep -q 'usr/lib/discourse-chat/discourse-chat$'

# 4. Fedora/RHEL/openSUSE .rpm package (cross-distro 64-bit SONAME Requires).
rpm_name="Discourse-Chat-$version-linux-$arch.rpm"
rpm_top="$PWD/.build/rpmbuild"
rm -rf "$rpm_top"
mkdir -p "$rpm_top/BUILD" "$rpm_top/BUILDROOT" "$rpm_top/RPMS" "$rpm_top/SOURCES" "$rpm_top/SPECS" "$rpm_top/SRPMS"
stage_pkg_usr "$rpm_top/SOURCES"

spec_file="$rpm_top/SPECS/discourse-chat.spec"
cat > "$spec_file" <<EOF
%global __os_install_post %{nil}
%global debug_package %{nil}
%global _build_id_links none

Name:           discourse-chat
Version:        $version
Release:        1
Summary:        Dedicated desktop chat app for Discourse communities
License:        MIT
URL:            https://github.com/pmusaraj/discourse-chat-app-wrapper
AutoReqProv:    no
Requires:       libgtk-3.so.0()(64bit)
Requires:       libwebkit2gtk-4.1.so.0()(64bit)
Requires:       libsoup-3.0.so.0()(64bit)
Requires:       libX11.so.6()(64bit)

%description
Discourse Chat App is a lightweight native webview app for one Discourse
chat site at a time, with browser-based authentication, isolated sessions,
and desktop notifications.

%install
rm -rf %{buildroot}
mkdir -p %{buildroot}
cp -a %{_sourcedir}/usr %{buildroot}/usr

%post
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi

%postun
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi

%files
%dir /usr/lib/discourse-chat
/usr/lib/discourse-chat/discourse-chat
/usr/lib/discourse-chat/launcher
/usr/lib/discourse-chat/icon.png
/usr/bin/discourse-chat
/usr/share/applications/$app_id.desktop
/usr/share/pixmaps/$app_id.png
/usr/share/icons/hicolor/scalable/apps/$app_id.svg
EOF

rpmbuild -bb --define "_topdir $rpm_top" --target "$rpm_arch" "$spec_file"
built_rpm=$(find "$rpm_top/RPMS/$rpm_arch" -maxdepth 1 -name '*.rpm' | head -n 1)
test -n "$built_rpm"
cp "$built_rpm" "$release_dir/$rpm_name"

echo "--- .rpm Requires ---"
rpm_reqs=$(rpm -qpR "$release_dir/$rpm_name")
printf '%s\n' "$rpm_reqs"
for req in 'libgtk-3.so.0()(64bit)' 'libwebkit2gtk-4.1.so.0()(64bit)' 'libsoup-3.0.so.0()(64bit)' 'libX11.so.6()(64bit)'; do
  printf '%s\n' "$rpm_reqs" | grep -Fxq "$req" || {
    echo "Missing expected RPM requirement: $req" >&2
    exit 1
  }
done
rpm_files=$(rpm -qpl "$release_dir/$rpm_name")
for sysdir in /usr/bin /usr/share/applications /usr/share/pixmaps /usr/share/icons/hicolor/scalable/apps; do
  if printf '%s\n' "$rpm_files" | grep -Fxq "$sysdir"; then
    echo "RPM must not own system directory: $sysdir" >&2
    exit 1
  fi
done
expected_size=$(stat -c%s dist/discourse-chat)
actual_size=$(rpm -qp --qf '[%{FILENAMES} %{FILESIZES}\n]' "$release_dir/$rpm_name" | awk '$1 == "/usr/lib/discourse-chat/discourse-chat" {print $2}')
if [[ "$actual_size" != "$expected_size" ]]; then
  echo "RPM binary size mismatch for discourse-chat (expected $expected_size, got ${actual_size:-missing}) — binary may have been stripped!" >&2
  exit 1
fi

# 5. Headless Xvfb smoke verification (driver, extracted tarball, and AppImage).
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
  LC_ALL=C sha256sum "$tarball_name" "$appimage_name" "$deb_name" "$rpm_name" > "SHA256SUMS-$arch"
)
echo "Linux release prepared in $release_dir; nothing has been published."
