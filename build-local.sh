#!/bin/bash
# Build PiPedal locally without using the Raspberry Pi.
# Usage: ./build-local.sh [x86|arm64]
#   x86   - native build for local testing, output build-x86/src/pipedald
#   arm64 - cross-compiled build for Raspberry Pi, output build-arm64/src/pipedald
set -euo pipefail

MODE="${1:-x86}"
ROOT="$(cd "$(dirname "$0")" && pwd)"
DEPS="${PIPEDAL_DEPS:-$HOME/.local/pipedal-deps}"
CROSS="${PIPEDAL_CROSS:-$HOME/.local/aarch64-cross}"
JOBS="${PIPEDAL_JOBS:-$(nproc)}"

case "$MODE" in
x86)
    BUILD_DIR="$ROOT/build-x86"
    if [ -d "$DEPS/usr" ]; then
        export PKG_CONFIG_PATH="$DEPS/usr/lib/x86_64-linux-gnu/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
        export CPLUS_INCLUDE_PATH="$DEPS/usr/include${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
        export LIBRARY_PATH="$DEPS/usr/lib/x86_64-linux-gnu${LIBRARY_PATH:+:$LIBRARY_PATH}"
    fi
    EXTRA_ARGS=()
    ;;
arm64)
    if [ ! -x "$CROSS/usr/bin/aarch64-linux-gnu-g++-14" ]; then
        echo "Missing arm64 cross toolchain at $CROSS" >&2
        exit 1
    fi
    BUILD_DIR="$ROOT/build-arm64"
    export PKG_CONFIG_LIBDIR="$CROSS/usr/lib/aarch64-linux-gnu/pkgconfig"
    unset PKG_CONFIG_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH
    EXTRA_ARGS=(-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/aarch64-toolchain.cmake")
    ;;
*)
    echo "Usage: $0 [x86|arm64]" >&2
    exit 1
    ;;
esac

if [ -d "$DEPS/ftxui-src" ]; then
    EXTRA_ARGS+=(-DFETCHCONTENT_SOURCE_DIR_FTXUI="$DEPS/ftxui-src" -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
fi

cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DPIPEDAL_DISABLE_COPYRIGHT_BUILD=ON \
    -DPIPEDAL_EXCLUDE_TESTS=ON \
    "${EXTRA_ARGS[@]}"
cmake --build "$BUILD_DIR" --target pipedald -- -j "$JOBS"
echo "Built: $BUILD_DIR/src/pipedald"
