#!/bin/sh
# Makes OXIDE-Installer-x86_64.AppImage from the PyInstaller binary (dist/OXIDE-Installer).
# Usage: build_appimage.sh [path to appimagetool]   (downloads it when not given)
set -eu
cd "$(dirname "$0")"
TOOL="${1:-}"
if [ -z "$TOOL" ]; then
    curl -sSL -o appimagetool https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
    chmod +x appimagetool
    TOOL=./appimagetool
fi
rm -rf AppDir
mkdir -p AppDir/usr/bin
cp dist/OXIDE-Installer AppDir/usr/bin/
cp AppRun OXIDE-Installer.desktop AppDir/
cp icon.png AppDir/oxide-installer.png
ARCH=x86_64 "$TOOL" --appimage-extract-and-run AppDir OXIDE-Installer-x86_64.AppImage
