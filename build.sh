#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
GEN_DIR="$BUILD_DIR/protocols"
mkdir -p "$BUILD_DIR" "$GEN_DIR"

PKGS=(wayland-server wayland-client wayland-egl egl glesv2 xkbcommon wayland-protocols)
TTY_PKGS=(libseat libdrm gbm libinput libudev)
ALL_PKGS=("${PKGS[@]}" "${TTY_PKGS[@]}")
for pkg in "${ALL_PKGS[@]}"; do
    if ! pkg-config --exists "$pkg"; then
        echo "error: missing pkg-config package: $pkg" >&2
        echo "Arch Linux: sudo pacman -S --needed base-devel clang pkgconf wayland wayland-protocols libdrm mesa libxkbcommon seatd libinput foot" >&2
        echo "Debian/Ubuntu: sudo apt install build-essential clang pkgconf wayland-protocols libwayland-dev libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev libxkbcommon-dev libseat-dev libinput-dev libudev-dev foot" >&2
        exit 1
    fi
done

for tool in clang wayland-scanner ar; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: required tool '$tool' not found in PATH" >&2
        exit 1
    fi
done

XML_ROOT="$(pkg-config --variable=pkgdatadir wayland-protocols)"
XDG_XML="$XML_ROOT/stable/xdg-shell/xdg-shell.xml"
DECO_XML="$XML_ROOT/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
PS_XML="$XML_ROOT/unstable/primary-selection/primary-selection-unstable-v1.xml"
LAYER_XML="$ROOT_DIR/protocols/wlr-layer-shell-unstable-v1.xml"
TI3_XML="$XML_ROOT/unstable/text-input/text-input-unstable-v3.xml"
IM2_XML="$ROOT_DIR/protocols/input-method-unstable-v2.xml"
VK1_XML="$ROOT_DIR/protocols/virtual-keyboard-unstable-v1.xml"
XDO_XML="$ROOT_DIR/protocols/xdg-output-unstable-v1.xml"
DM_BUF_XML="$ROOT_DIR/protocols/linux-dmabuf-v1.xml"
ACT_XML="$ROOT_DIR/protocols/xdg-activation-v1.xml"
LOCK_XML="$ROOT_DIR/protocols/ext-session-lock-v1.xml"
PRES_XML="$ROOT_DIR/protocols/presentation-time.xml"
FRAC_XML="$ROOT_DIR/protocols/fractional-scale-v1.xml"
VP_XML="$ROOT_DIR/protocols/viewporter.xml"
if [[ ! -f "$XDG_XML" || ! -f "$DECO_XML" || ! -f "$PS_XML" || ! -f "$LAYER_XML" || ! -f "$TI3_XML" || ! -f "$IM2_XML" || ! -f "$VK1_XML" || ! -f "$XDO_XML" || ! -f "$DM_BUF_XML" || ! -f "$ACT_XML" || ! -f "$LOCK_XML" || ! -f "$PRES_XML" || ! -f "$FRAC_XML" || ! -f "$VP_XML" ]]; then
    echo "error: protocol XML not found under $XML_ROOT (install wayland-protocols)" >&2
    exit 1
fi

echo "[1/3] Generating protocol code..."
wayland-scanner server-header "$XDG_XML"  "$GEN_DIR/xdg-shell-server-protocol.h"
wayland-scanner private-code  "$XDG_XML"  "$GEN_DIR/xdg-shell-protocol.c"
wayland-scanner client-header "$XDG_XML"  "$GEN_DIR/xdg-shell-client-protocol.h"

wayland-scanner server-header "$DECO_XML" "$GEN_DIR/xdg-decoration-server-protocol.h"
wayland-scanner private-code  "$DECO_XML" "$GEN_DIR/xdg-decoration-protocol.c"

wayland-scanner server-header "$PS_XML"   "$GEN_DIR/primary-selection-server-protocol.h"
wayland-scanner private-code  "$PS_XML"   "$GEN_DIR/primary-selection-protocol.c"
wayland-scanner client-header "$PS_XML"   "$GEN_DIR/primary-selection-client-protocol.h"

wayland-scanner server-header "$LAYER_XML" "$GEN_DIR/wlr-layer-shell-server-protocol.h"
wayland-scanner private-code  "$LAYER_XML" "$GEN_DIR/wlr-layer-shell-protocol.c"
wayland-scanner client-header "$LAYER_XML" "$GEN_DIR/wlr-layer-shell-client-protocol.h"

wayland-scanner server-header "$TI3_XML"   "$GEN_DIR/text-input-unstable-v3-server-protocol.h"
wayland-scanner private-code  "$TI3_XML"   "$GEN_DIR/text-input-unstable-v3-protocol.c"
wayland-scanner client-header "$TI3_XML"   "$GEN_DIR/text-input-unstable-v3-client-protocol.h"

wayland-scanner server-header "$IM2_XML"   "$GEN_DIR/input-method-unstable-v2-server-protocol.h"
wayland-scanner private-code  "$IM2_XML"   "$GEN_DIR/input-method-unstable-v2-protocol.c"
wayland-scanner client-header "$IM2_XML"   "$GEN_DIR/input-method-unstable-v2-client-protocol.h"

wayland-scanner server-header "$XDO_XML"   "$GEN_DIR/xdg-output-server-protocol.h"
wayland-scanner private-code  "$XDO_XML"   "$GEN_DIR/xdg-output-protocol.c"
wayland-scanner client-header "$XDO_XML"   "$GEN_DIR/xdg-output-client-protocol.h"
wayland-scanner server-header "$VK1_XML"   "$GEN_DIR/virtual-keyboard-unstable-v1-server-protocol.h"
wayland-scanner private-code  "$VK1_XML"   "$GEN_DIR/virtual-keyboard-unstable-v1-protocol.c"
wayland-scanner client-header "$VK1_XML"   "$GEN_DIR/virtual-keyboard-unstable-v1-client-protocol.h"
wayland-scanner server-header "$DM_BUF_XML" "$GEN_DIR/linux-dmabuf-v1-server-protocol.h"
wayland-scanner private-code  "$DM_BUF_XML" "$GEN_DIR/linux-dmabuf-v1-protocol.c"
wayland-scanner client-header "$DM_BUF_XML" "$GEN_DIR/linux-dmabuf-v1-client-protocol.h"
wayland-scanner server-header "$ACT_XML"   "$GEN_DIR/xdg-activation-v1-server-protocol.h"
wayland-scanner private-code  "$ACT_XML"   "$GEN_DIR/xdg-activation-v1-protocol.c"
wayland-scanner client-header "$ACT_XML"   "$GEN_DIR/xdg-activation-v1-client-protocol.h"
wayland-scanner server-header "$LOCK_XML"  "$GEN_DIR/ext-session-lock-server-protocol.h"
wayland-scanner private-code  "$LOCK_XML"  "$GEN_DIR/ext-session-lock-protocol.c"
wayland-scanner client-header "$LOCK_XML"  "$GEN_DIR/ext-session-lock-client-protocol.h"
wayland-scanner server-header "$PRES_XML"  "$GEN_DIR/presentation-time-server-protocol.h"
wayland-scanner private-code  "$PRES_XML"  "$GEN_DIR/presentation-time-protocol.c"
wayland-scanner client-header "$PRES_XML"  "$GEN_DIR/presentation-time-client-protocol.h"
wayland-scanner server-header "$FRAC_XML"  "$GEN_DIR/fractional-scale-v1-server-protocol.h"
wayland-scanner private-code  "$FRAC_XML"  "$GEN_DIR/fractional-scale-v1-protocol.c"
wayland-scanner client-header "$FRAC_XML"  "$GEN_DIR/fractional-scale-v1-client-protocol.h"
wayland-scanner server-header "$VP_XML"    "$GEN_DIR/viewporter-server-protocol.h"
wayland-scanner private-code  "$VP_XML"    "$GEN_DIR/viewporter-protocol.c"
wayland-scanner client-header "$VP_XML"    "$GEN_DIR/viewporter-client-protocol.h"

echo "[2/3] Compiling C shim..."
CFLAGS=(-O2 -Wall -Wextra -Wno-unused-parameter -fPIC -I"$ROOT_DIR/c_shim" -I"$GEN_DIR" $(pkg-config --cflags "${ALL_PKGS[@]}"))
OBJS=()
for src in server_shim.c xdg_shim.c nested_shim.c data_shim.c layer_shell.c subsurface_shim.c ime_shim.c xdg_output_shim.c tty_shim.c dmabuf_shim.c cursor_shim.c activation_shim.c session_lock_shim.c presentation_shim.c scale_shim.c viewporter_shim.c; do
    obj="$BUILD_DIR/${src%.c}.o"
    clang "${CFLAGS[@]}" -c "$ROOT_DIR/c_shim/$src" -o "$obj"
    OBJS+=("$obj")
done
for gen in xdg-shell-protocol.c xdg-decoration-protocol.c primary-selection-protocol.c wlr-layer-shell-protocol.c text-input-unstable-v3-protocol.c input-method-unstable-v2-protocol.c virtual-keyboard-unstable-v1-protocol.c xdg-output-protocol.c linux-dmabuf-v1-protocol.c xdg-activation-v1-protocol.c ext-session-lock-protocol.c presentation-time-protocol.c fractional-scale-v1-protocol.c viewporter-protocol.c; do
    obj="$BUILD_DIR/${gen%.c}.o"
    clang "${CFLAGS[@]}" -c "$GEN_DIR/$gen" -o "$obj"
    OBJS+=("$obj")
done
ar rcs "$BUILD_DIR/libshim.a" "${OBJS[@]}"

EXTRA_SYSROOT=()
if [[ -n "${TESSERA_SYSROOT:-}" ]]; then
    EXTRA_SYSROOT=(--sysroot="$TESSERA_SYSROOT" -B"$TESSERA_SYSROOT/usr/lib/x86_64-linux-gnu")
fi

if [[ -f "$ROOT_DIR/tests/popup_client.c" ]]; then
    echo "[2b/3] Building popup test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/popup_client.c" "$BUILD_DIR/xdg-shell-protocol.o" \
        -o "$BUILD_DIR/popup_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m3_client.c" ]]; then
    echo "[2c/3] Building M3 layer/clipboard test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m3_client.c" \
        "$BUILD_DIR/wlr-layer-shell-protocol.o" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/primary-selection-protocol.o" \
        -o "$BUILD_DIR/m3_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m3b_client.c" ]]; then
    echo "[2d/3] Building M3b subsurface/IME test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m3b_client.c" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/text-input-unstable-v3-protocol.o" \
        "$BUILD_DIR/input-method-unstable-v2-protocol.o" \
        -o "$BUILD_DIR/m3b_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m6_dmabuf_client.c" ]]; then
    echo "[2e/3] Building M6 dmabuf test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m6_dmabuf_client.c" \
        "$BUILD_DIR/linux-dmabuf-v1-protocol.o" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        -o "$BUILD_DIR/m6_dmabuf_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m7_client.c" ]]; then
    echo "[2f/3] Building M7 cursor/activation test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m7_client.c" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/xdg-activation-v1-protocol.o" \
        -o "$BUILD_DIR/m7_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m8_client.c" ]]; then
    echo "[2g/3] Building M8 lock/DND test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m8_client.c" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/ext-session-lock-protocol.o" \
        -o "$BUILD_DIR/m8_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m9_client.c" ]]; then
    echo "[2h/3] Building M9 presentation/scale/xdg-state test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m9_client.c" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/presentation-time-protocol.o" \
        "$BUILD_DIR/fractional-scale-v1-protocol.o" \
        "$BUILD_DIR/viewporter-protocol.o" \
        -o "$BUILD_DIR/m9_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

if [[ -f "$ROOT_DIR/tests/m10_client.c" ]]; then
    echo "[2i/3] Building M10 viewporter/state/input test client..."
    clang -O2 -Wall -Wno-unused-parameter "${EXTRA_SYSROOT[@]}" -I"$GEN_DIR" $(pkg-config --cflags wayland-client) \
        "$ROOT_DIR/tests/m10_client.c" \
        "$BUILD_DIR/xdg-shell-protocol.o" \
        "$BUILD_DIR/presentation-time-protocol.o" \
        "$BUILD_DIR/fractional-scale-v1-protocol.o" \
        "$BUILD_DIR/viewporter-protocol.o" \
        -o "$BUILD_DIR/m10_client" $(pkg-config --libs wayland-client) \
        ${TESSERA_EXTRA_LINK_FLAGS:-}
fi

echo "[3/3] Building tessera (Odin)..."
LIBS=($(pkg-config --libs "${ALL_PKGS[@]}"))
SYSROOT_LINK_FLAGS=""
for f in "${EXTRA_SYSROOT[@]}"; do SYSROOT_LINK_FLAGS="$SYSROOT_LINK_FLAGS $f"; done
odin build "$ROOT_DIR/src" -out:"$BUILD_DIR/tessera" -debug \
    -extra-linker-flags:"$SYSROOT_LINK_FLAGS -L$BUILD_DIR $TESSERA_EXTRA_LINK_FLAGS ${LIBS[*]}"

echo "Built: $BUILD_DIR/tessera"
