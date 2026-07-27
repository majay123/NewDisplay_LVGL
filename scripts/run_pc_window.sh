#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
PYTHON=${PYTHON:-python3}
BUILD_DIR=${HMI_SDL_BUILD_DIR:-"$ROOT/build/sdl"}
BUNDLE_DIR=${HMI_BUNDLE_DIR:-"$ROOT/build/stage_a_bundle"}
BUNDLE="$BUNDLE_DIR/HMI_UI_BUNDLE.uipkg"

command -v "$PYTHON" >/dev/null 2>&1 || {
    echo "ERROR: Python 3.9 or newer was not found: $PYTHON" >&2
    exit 1
}
command -v cmake >/dev/null 2>&1 || {
    echo "ERROR: CMake 3.20 or newer was not found." >&2
    exit 1
}

"$PYTHON" -B "$ROOT/tools/uipkg_tool.py" build \
    "$ROOT/examples/customer_ui" "$BUNDLE_DIR"

cmake -S "$ROOT" -B "$BUILD_DIR" \
    -DHMI_ENABLE_SDL_PC_PORT=ON \
    -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --config Release --parallel

APP="$BUILD_DIR/hmi_pc_window_sdl"
if [ ! -x "$APP" ]; then
    APP="$BUILD_DIR/Release/hmi_pc_window_sdl"
fi
if [ ! -x "$APP" ]; then
    echo "ERROR: hmi_pc_window_sdl was not produced under $BUILD_DIR" >&2
    exit 1
fi

exec "$APP" "$BUNDLE" "$@"
