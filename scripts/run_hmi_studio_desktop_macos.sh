#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
APP="$ROOT/build/desktop/macos/MassageChairHMIStudio.app"
if [ ! -x "$APP/Contents/MacOS/MassageChairHMIStudio" ]; then
  "$ROOT/scripts/build_hmi_studio_desktop_macos.sh"
fi
exec open "$APP"
