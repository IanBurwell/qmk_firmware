#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
OUT_DIR="$SCRIPT_DIR/out"

cd "$REPO_ROOT"
mkdir -p "$OUT_DIR"

DO_COMPILE=0
for arg in "$@"; do
    case "$arg" in
        --compile)
            DO_COMPILE=1
            ;;
        *)
            echo "Unknown option: $arg (supported: --compile)" >&2
            exit 1
            ;;
    esac
done

if [[ "$DO_COMPILE" == "1" ]]; then
    echo "[0/3] Compiling QMK firmware (sofle_pico:default)..."
    qmk compile -kb sofle_pico -km default
fi

echo "[1/3] Compiling & running C E2E verification (verify_keymap_e2e.c)..."
gcc -Wall -Wextra -Werror -O2 \
    -Ikeyboards/sofle_pico/tests/mock_inc \
    -I. \
    -Iquantum \
    -Iquantum/keymap_extras \
    -Iquantum/sequencer \
    -Iquantum/process_keycode \
    -Itmk_core/protocol \
    keyboards/sofle_pico/tests/verify_keymap_e2e.c \
    -o "$OUT_DIR/verify_keymap_e2e"
"$OUT_DIR/verify_keymap_e2e" "$OUT_DIR"

echo "[2/3] Rendering simulated OLED framebuffer preview..."
python3 keyboards/sofle_pico/tests/render_c_frames.py "$OUT_DIR" "$OUT_DIR/oled_layout_preview.png"

echo "[3/3] Running Python unit tests..."
python3 -m unittest discover -v -s keyboards/sofle_pico/tests -p "test_sofle_*.py"
