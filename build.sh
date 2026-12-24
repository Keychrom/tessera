#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
mkdir -p "$BUILD_DIR"

if ! pkg-config --exists wayland-server; then
    echo "error: missing pkg-config package: wayland-server (install 'wayland' on Arch Linux)" >&2
    exit 1
fi

CFLAGS=(-O2 -Wall -Wextra -fPIC $(pkg-config --cflags wayland-server))
LIBS=($(pkg-config --libs wayland-server))

echo "[1/2] Compiling C shim..."
clang -c "${CFLAGS[@]}" "$ROOT_DIR/c_shim/server_shim.c" -o "$BUILD_DIR/server_shim.o"
ar rcs "$BUILD_DIR/libshim.a" "$BUILD_DIR/server_shim.o"

echo "[2/2] Building tessera (Odin)..."
odin build "$ROOT_DIR/src" -out:"$BUILD_DIR/tessera" -debug \
    -extra-linker-flags:"-L$BUILD_DIR ${LIBS[*]}"

echo "Built: $BUILD_DIR/tessera"
