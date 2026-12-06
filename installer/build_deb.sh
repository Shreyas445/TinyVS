#!/usr/bin/env bash
# Tiny VS - Native .deb Installer Builder for Linux & Raspberry Pi OS (arm64 / armhf / amd64)
# Creates an installable/uninstallable system app (`sudo apt install ./dist/tinyvs_*.deb`)

set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="1.0.0"
ARCH="$(dpkg --print-architecture 2>/dev/null || uname -m)"
case "$ARCH" in
    x86_64)  ARCH="amd64" ;;
    aarch64) ARCH="arm64" ;;
    armv7l)  ARCH="armhf" ;;
esac

if [ ! -f "dist/tinyvs" ]; then
    echo "[Tiny VS] Compiling Linux/Raspberry Pi binary first..."
    make
fi

STAGE="build/deb_stage/tinyvs_${VERSION}_${ARCH}"
rm -rf "$STAGE"
mkdir -p "$STAGE/DEBIAN"
mkdir -p "$STAGE/usr/bin"
mkdir -p "$STAGE/usr/share/applications"
mkdir -p "$STAGE/usr/share/icons/hicolor/scalable/apps"

cp dist/tinyvs "$STAGE/usr/bin/tinyvs"
chmod 755 "$STAGE/usr/bin/tinyvs"

cat > "$STAGE/usr/bin/tvs" << 'EOF'
#!/usr/bin/env sh
nohup /usr/bin/tinyvs "$@" >/dev/null 2>&1 &
EOF
chmod 755 "$STAGE/usr/bin/tvs"

cp resources/tinyvs.svg "$STAGE/usr/share/icons/hicolor/scalable/apps/tinyvs.svg"

cat > "$STAGE/usr/share/applications/tinyvs.desktop" << 'EOF'
[Desktop Entry]
Name=Tiny VS
Comment=Ultra-Lightweight Native Code Editor
Exec=/usr/bin/tinyvs %F
Icon=tinyvs
Terminal=false
Type=Application
Categories=Development;IDE;TextEditor;
MimeType=text/plain;inode/directory;
StartupWMClass=TinyVS
EOF

cat > "$STAGE/DEBIAN/control" << EOF
Package: tinyvs
Version: ${VERSION}
Section: devel
Priority: optional
Architecture: ${ARCH}
Depends: libx11-6, libc6, libstdc++6
Maintainer: Tiny VS Open Source Contributors
Description: Ultra-lightweight native VS Code alternative in C++
 Blazing-fast code editor built in pure C++ with near-zero RAM and storage
 footprint. Runs effortlessly on Raspberry Pi and 4GB DDR3 laptops.
EOF

dpkg-deb --build --root-owner-group "$STAGE" "dist/tinyvs_${VERSION}_${ARCH}.deb"
echo "[SUCCESS] Built Linux/Raspberry Pi package: dist/tinyvs_${VERSION}_${ARCH}.deb"
echo "Install with: sudo apt install ./dist/tinyvs_${VERSION}_${ARCH}.deb"
echo "Uninstall with: sudo apt remove tinyvs"
