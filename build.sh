#!/bin/bash
# Builds "build/Editor PDF.app". Needs only the Xcode Command Line Tools.
set -euo pipefail
cd "$(dirname "$0")"
# UNIVERSAL=1 also builds for Intel; that needs the full Xcode.
OPTIONS=(-c release)
[ -n "${UNIVERSAL:-}" ] && OPTIONS+=(--arch arm64 --arch x86_64)
swift build "${OPTIONS[@]}"
BIN="$(swift build "${OPTIONS[@]}" --show-bin-path)/EditorPDF"
APP="build/Editor PDF.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/EditorPDF"
cp Support/Info.plist "$APP/Contents/Info.plist"
cp LICENSE "$APP/Contents/Resources/LICENSE"
ICONS="$(mktemp -d)/AppIcon.iconset"
mkdir -p "$ICONS"
swift Support/icon.swift "$ICONS"
iconutil -c icns "$ICONS" -o "$APP/Contents/Resources/AppIcon.icns"
codesign --force --sign - "$APP"
echo "Lista: $APP"
