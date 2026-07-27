#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
APP_NAME=MassageChairHMIStudio.app
DEST=${1:-"$ROOT/build/desktop/macos/$APP_NAME"}
CONTENTS="$DEST/Contents"
MACOS="$CONTENTS/MacOS"
RESOURCES="$CONTENTS/Resources"
SOURCE="$ROOT/apps/hmi_studio_desktop/macos/main.m"
BINARY="$MACOS/MassageChairHMIStudio"
MODULE_CACHE="$ROOT/build/desktop/cache/clang"

rm -rf "$DEST"
mkdir -p "$MACOS" "$RESOURCES/tools/hmi_studio" "$RESOURCES/docs/contracts" "$RESOURCES/examples"

mkdir -p "$MODULE_CACHE"
CLANG_MODULE_CACHE_PATH="$MODULE_CACHE" xcrun clang \
  -O2 \
  -fobjc-arc \
  -fmodules \
  -mmacosx-version-min=13.0 \
  "$SOURCE" \
  -o "$BINARY" \
  -framework Cocoa \
  -framework WebKit

cp "$ROOT/apps/hmi_studio_desktop/macos/Info.plist.in" "$CONTENTS/Info.plist"
cp "$ROOT/tools/uipkg_tool.py" "$RESOURCES/tools/uipkg_tool.py"
cp "$ROOT/tools/hmi_studio/server.py" "$RESOURCES/tools/hmi_studio/server.py"
cp -R "$ROOT/tools/hmi_studio/static" "$RESOURCES/tools/hmi_studio/static"
cp "$ROOT/docs/contracts/ui_semantic_registry_v1.yaml" "$RESOURCES/docs/contracts/ui_semantic_registry_v1.yaml"
cp -R "$ROOT/examples/customer_ui" "$RESOURCES/examples/customer_ui"
cp -R "$ROOT/examples/itsu_ui" "$RESOURCES/examples/itsu_ui"
find "$RESOURCES" -name '__pycache__' -type d -prune -exec rm -rf {} +
find "$RESOURCES" -name '.DS_Store' -type f -delete

chmod +x "$BINARY"
if command -v codesign >/dev/null 2>&1; then
  codesign --force --deep --sign - "$DEST" >/dev/null
fi

SELFTEST_HOME="$ROOT/build/desktop/selftest-home"
HMI_STUDIO_HOME="$SELFTEST_HOME" "$BINARY" --self-test

ARCHIVE=${HMI_DESKTOP_ARCHIVE:-"$ROOT/build/desktop/macos/MassageChairHMIStudio-macos-$(uname -m).zip"}
rm -f "$ARCHIVE"
ditto -c -k --sequesterRsrc --keepParent "$DEST" "$ARCHIVE"

printf 'macOS desktop app: %s\n' "$DEST"
printf 'macOS archive: %s\n' "$ARCHIVE"
