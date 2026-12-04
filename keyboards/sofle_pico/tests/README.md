# Sofle Pico Verification & Simulation Tools

All automated C E2E checks, OLED framebuffer simulation, and Python `host_sync` tests live in this directory.

## Quick Run

From the repository root:

```bash
bash keyboards/sofle_pico/tests/run_tests.sh
```

Pass `--compile` to also run `qmk compile -kb sofle_pico -km default` (note: `test_sofle_flash.py` checks `sofle_pico_default.uf2` at the repo root):

```bash
bash keyboards/sofle_pico/tests/run_tests.sh --compile
```

## Tool Inventory

| Tool | Purpose | Output |
| :--- | :--- | :--- |
| [run_tests.sh](run_tests.sh) | One-command runner for C E2E, OLED preview render, Python tests, and optional firmware compile. | Console summary + `out/` artifacts |
| [verify_keymap_e2e.c](verify_keymap_e2e.c) | Host-compiled C E2E harness (`-Wall -Wextra -Werror`) that `#include`s `keyboards/sofle_pico/keymaps/default/keymap.c` with QMK hardware stubs. Tests keymap assertions, TRRS/Dual-USB Raw HID `0xF0` sync, wake propagation, RGB presets & persistence, GP24 button / RGB Info OLED app, Caps Lock on both `GP25` LEDs, `HA_HEX_TOGG`, `WIN_AUD_SWP`, `HOST_SYNC_SETUP` 1.5s hold & OS macro state machine, bootloader ACK/identify, and OLED bounds safety. | Dumps 1024-byte `fb_*.bin` SSD1306 framebuffers into `out/` |
| [mock_inc/](mock_inc/) | Minimal mock headers (`via.h`, `raw_hid.h`, `rgb_matrix.h`, `split_util.h`, `transactions.h`, `sync_timer.h`, `dynamic_keymap.h`, `keymap_introspection.h`) allowing `keymap.c` to compile natively with `gcc`. | — |
| [render_c_frames.py](render_c_frames.py) | Converts the `fb_*.bin` OLED dumps into a 3x-scaled visual sprite sheet so OLED layout, glyph, and badge changes can be inspected directly as an image without flashing hardware. | `out/oled_layout_preview.png` |
| [test_sofle_sync.py](test_sofle_sync.py) | Tests `sofle_sync.py` HID descriptor detection, report normalization, Left/Right pairing handshake, packet relay, Home Assistant webhook/REST dispatching, Windows Core Audio COM (`ctypes`) routing, file logging under headless `stdout=None`, recovery retries, Linux `hidraw`, Win32 overlapped I/O, and `hidapi`. | `unittest` |
| [test_sofle_flash.py](test_sofle_flash.py) | Tests `sofle_flash.py` UF2 validation (real + synthetic), Raw HID identify/bootloader packets, Win32/Linux RP2040 mount discovery, WSL handoff command generation, and sequential LEFT→RIGHT orchestration. | `unittest` |
| [test_sofle_install.py](test_sofle_install.py) | Tests `install.sh` syntax, fresh install, `--local` / `--source-dir` offline mode, SHA-256 idempotent updates, config preservation, and `install.ps1` PowerShell 5.1 syntax + Scheduled Task / local source checks. | `unittest` |
| [test_sofle_workflow.py](test_sofle_workflow.py) | Tests `.github/workflows/build_sofle_pico.yml` YAML structure and incremental semantic version tag computation logic. | `unittest` |

## Updating Tests When Changing Behavior

- **Keymap / OLED / `keymap.c` logic changes**: Update/add assertions in [verify_keymap_e2e.c](verify_keymap_e2e.c), run `bash keyboards/sofle_pico/tests/run_tests.sh`, and visually inspect `keyboards/sofle_pico/tests/out/oled_layout_preview.png`.
- **Host service / flasher / installer / workflow changes**: Add unit tests in the corresponding `test_sofle_*.py` file. Keep `test_install_ps1_powershell51_compatibility` green so `install.ps1` stays compatible with Windows PowerShell 5.1.
