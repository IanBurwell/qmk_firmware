# Sofle Pico Personal QMK Fork — Agent Guide

## Scope & Boundaries

This repository is a personal fork of QMK (`ib-sofle-pico` branch). **Only Sofle Pico work is maintained here**:

- **Edit only**:
  - `keyboards/sofle_pico/` (firmware, keymap, host sync tools, installers, and tests)
  - `.github/workflows/build_sofle_pico.yml` (CI firmware build & incremental release tagging)
  - Root `AGENTS.md` / `CLAUDE.md` (agent documentation)
- **Do not edit**: QMK core (`quantum/`, `tmk_core/`, `platforms/`, `drivers/`, `lib/`), other keyboards under `keyboards/`, or unrelated upstream `.github/workflows/*.yml` files.

---

## Repository Map

| Path | Role |
| :--- | :--- |
| `keyboards/sofle_pico/keyboard.json` | Hardware definition: RP2040, USB VID `0x4A54` / PID `0x5350`, `max_brightness: 180`, 128×64 OLED, encoders (`GP14`/`GP15`), WS2812 (`GP0`), `split_count: [29, 29]`, Right top-right matrix `[5, 0]`. |
| `keyboards/sofle_pico/config.h` | Split serial (`GP16`/`GP17` full-duplex), `EE_HANDS`, `I2CD1` (`GP6`/`GP7`), `USR_BTN_SYNC` + `SETTINGS_SYNC`, `RPC_M2S_BUFFER_SIZE 72`, `VIA_EEPROM_CUSTOM_CONFIG_SIZE 4`, `EECONFIG_USER_DATA_SIZE 144`, `SPLIT_USB_TIMEOUT 4000`, `SPLIT_WATCHDOG_ENABLE` (`8000`). |
| `keyboards/sofle_pico/keymaps/default/rules.mk` | Enables `TRI_LAYER_ENABLE`, `VIA_ENABLE`, `ENCODER_MAP_ENABLE`, `OS_DETECTION_ENABLE`. |
| `keyboards/sofle_pico/keymaps/default/keymap.c` | Custom firmware logic (see Architecture below). |
| `keyboards/sofle_pico/keymaps/default/host_sync/` | Pure-stdlib host relay daemon (`sofle_sync.py`), dual-half UF2 updater (`sofle_flash.py`), installers (`install.ps1`, `install.sh`), Windows/Linux service manifests, and `README.md`. |
| `keyboards/sofle_pico/tests/` | Repo-native offline C E2E harness, mock QMK headers, OLED framebuffer PNG renderer, Python unit test suite, and `run_tests.sh`. |
| `.github/workflows/build_sofle_pico.yml` | Builds `sofle_pico:default` `.uf2` on changes to `keyboards/sofle_pico/**` (excluding `host_sync/**`) and auto-tags releases. |

---

## Architecture Notes

### Firmware (`keyboards/sofle_pico/keymaps/default/keymap.c`)
- **Layers & Tri-Layer**: `_QWERTY`, `_LOWER`, `_RAISE`, `_ADJUST`. Works both over TRRS split and in **Dual-USB mode** (both halves plugged into USB with no TRRS cable).
- **Custom Keycodes**:
  - `HA_HEX_TOGG` (`_ADJUST` Left `F`): sends Raw HID `0xF0` host action to toggle Home Assistant hex lights asynchronously.
  - `WIN_AUD_SWP` (`_ADJUST` Left `D`): swaps Windows default playback output between configured headset/speakers; OLED icon dynamically reflects active output (`MSG_HOST_STATUS`).
  - `HOST_SYNC_SETUP` (`_RAISE` Right `[5][0]` top-right corner, held **1.5s** per `HOST_SETUP_HOLD_MS = 1500U`): detects OS (`OS_DETECTION_ENABLE`, or hold `Shift` for Linux / `Ctrl` for Windows), opens a terminal/Run box, and launches the GitHub installer (`Esc` cancels at any time; release before 1.5s cancels before launch).
- **OLEDs & Indicators**:
  - 64×128 rotated dynamic keymap + encoder OLED UI, `OLED_APP_RGB_INFO` (2/3), and `OLED_APP_SETTINGS` (3/3: TRRS boot detect toggle defaulting OFF, OLED/RGB idle timeouts, OLED brightness, synced reboot) synced across both halves.
  - Both blue user LEDs (`GP25` via `USR_LED_PIN`) indicate **Caps Lock** across TRRS and Dual-USB modes.
  - RP2040 USB suspend/wake recovery, full-chip `watchdog_reboot()` `mcu_reset()` override, default-master `is_keyboard_master_impl()` override (when TRRS is OFF), orphaned-slave `GP24` reboot escape hatch, and watchdog helpers (`SOFLE_USB_RECOVERY_ENABLED`).
  - Flash-hash check resets stale VIA dynamic keymaps cleanly on firmware layout changes.
  - Check `_Static_assert(sizeof(slave_sync_packet_t) <= RPC_M2S_BUFFER_SIZE)`: any change to `slave_sync_packet_t` must still fit within **72 bytes**.

### Host Service & Flasher (`keyboards/sofle_pico/keymaps/default/host_sync/`)
- **`sofle_sync.py`**: Bridges Left and Right halves over Raw HID command `0xF0` (`win32` overlapped I/O on Windows, `hidraw` on Linux, `hidapi` fallback), manages HA webhooks/REST and Windows Core Audio COM (`ctypes` `IPolicyConfig`), writes rotating logs to `sofle_sync.log` when headless (`pythonw.exe` where `sys.stdout is None`), and wraps backend loops in `run_backend_with_recovery()` with exponential backoff.
- **`sofle_flash.py`**: Validates RP2040 `.uf2` files, identifies Left/Right halves over Raw HID, reboots each half into `RPI-RP2` sequentially (or supports pre-mounted bootloader drives / TRRS `--side`), and verifies re-enumeration.
- **`install.ps1` / `install.sh`**: SHA-256 idempotent installer/updater. On Windows, registers per-user Scheduled Task `SoflePicoSync` (`RestartCount 999`, battery-safe, unlimited execution time, legacy Startup `.lnk` cleanup); on Linux, installs udev rules + `systemd --user` service. Supports offline local testing without an HTTP server via `-Local` / `-SourceDir` (`--local` / `--source-dir`).

---

## Invariants & Gotchas

1. **Zero third-party Python dependencies**: `sofle_sync.py` and `sofle_flash.py` must stay **100% Python stdlib** (Python 3.9+ cleanly, no `pip install` needed).
2. **PowerShell 5.1 compatibility**: `install.ps1` must run under Windows PowerShell 5.1 (`#Requires -Version 5.1`). Never use PowerShell 7+ operators (`??`, `?:`, `&&`, `||`) or `$var?` inside double-quoted strings. Enforced by `test_sofle_install.py`.
3. **Preserve hardware limits**: Keep `"max_brightness": 180` in `keyboard.json` and never commit user secrets (`ha_config.json`, `audio_config.json`, `sofle_sync.log` are gitignored in `host_sync/.gitignore`).
4. **Remote installer URLs**: Firmware macro `host_setup_cmd_win`/`host_setup_cmd_unix` and installers point to the `ib-sofle-pico` branch on GitHub (`https://raw.githubusercontent.com/IanBurwell/qmk_firmware/ib-sofle-pico/keyboards/sofle_pico/keymaps/default/host_sync`). Remember changes only go live for remote one-liners once pushed to `ib-sofle-pico`.
5. **Local installer testing (no HTTP server required)**:
   - Windows PowerShell (from WSL checkout):
     `powershell -NoP -EP Bypass -File "\\wsl.localhost\Ubuntu\home\en\qmk_firmware\keyboards\sofle_pico\keymaps\default\host_sync\install.ps1" -Local -NoPause`
   - Linux/macOS:
     `bash keyboards/sofle_pico/keymaps/default/host_sync/install.sh --local`
6. **Flashing from WSL2**: `sofle_flash.py` delegates to Windows `python.exe`, which can hang if WSL-to-Windows interop is unresponsive in an agent shell. Running directly from Windows PowerShell works reliably:
   `python.exe "\\wsl.localhost\Ubuntu\home\en\qmk_firmware\keyboards\sofle_pico\keymaps\default\host_sync\sofle_flash.py" --uf2 "\\wsl.localhost\Ubuntu\home\en\qmk_firmware\sofle_pico_default.uf2"`
7. **Toolchains in sandboxes**: `arm-none-eabi-gcc` may live outside a restricted command sandbox when running `qmk compile -kb sofle_pico -km default`. Always confirm `.build` artifacts aren't committed (gitignored at root).

---

## Verification Workflow & Tools

All offline C, OLED, and Python tests are self-contained under `keyboards/sofle_pico/tests/` (see [`keyboards/sofle_pico/tests/README.md`](keyboards/sofle_pico/tests/README.md)):

```bash
# Run C E2E tests (-Wall -Wextra -Werror), render OLED preview PNG, and run Python unit tests:
bash keyboards/sofle_pico/tests/run_tests.sh

# Include full RP2040 firmware build (produces sofle_pico_default.uf2) + UF2 validation:
bash keyboards/sofle_pico/tests/run_tests.sh --compile
```

- **Firmware build only**: `qmk compile -kb sofle_pico -km default` (must compile with **0 warnings**).
- **Visual OLED inspection**: After running `run_tests.sh`, inspect `keyboards/sofle_pico/tests/out/oled_layout_preview.png` (and update `verify_keymap_e2e.c` / `test_sofle_*.py` whenever changing keymaps, OLED UI, HID protocols, installers, or workflows).
