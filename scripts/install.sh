#!/usr/bin/env bash
# Install tessera binary, TTY session wrapper, and wayland-sessions desktop entry.
# Usage: sudo ./scripts/install.sh [--build]
# Env overrides: PREFIX (default /usr/local), DESTDIR (staging dir), SESSION_DATADIR (default /usr/share)
set -euo pipefail

PREFIX="${PREFIX:-/usr/local}"
DESTDIR="${DESTDIR:-}"
SESSION_DATADIR="${SESSION_DATADIR:-/usr/share}"

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
BIN_SRC="$ROOT_DIR/build/tessera"

if [[ "${1:-}" == "--build" ]]; then
    (cd "$ROOT_DIR" && ./build.sh)
fi
if [[ ! -x "$BIN_SRC" ]]; then
    echo "install.sh: $BIN_SRC not found. Run ./build.sh first (or pass --build)." >&2
    exit 1
fi

BINDIR="$DESTDIR$PREFIX/bin"
SESDIR="$DESTDIR$SESSION_DATADIR/wayland-sessions"

install -Dm755 "$BIN_SRC" "$BINDIR/tessera"
install -Dm755 "$ROOT_DIR/assets/tessera-session" "$BINDIR/tessera-session"
mkdir -p "$SESDIR"
sed "s|^Exec=.*|Exec=$PREFIX/bin/tessera-session|" "$ROOT_DIR/assets/tessera.desktop" > "$SESDIR/tessera.desktop"
chmod 644 "$SESDIR/tessera.desktop"

echo "Installed:"
echo "  $BINDIR/tessera"
echo "  $BINDIR/tessera-session"
echo "  $SESDIR/tessera.desktop"
