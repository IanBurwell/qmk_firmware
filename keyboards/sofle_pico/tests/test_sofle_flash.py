#!/usr/bin/env python3
"""Unit tests for sofle_flash.py (UF2 validation, protocol, Win32/Linux mounts, WSL, state machine)."""

import ctypes
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "keyboards/sofle_pico/keymaps/default/host_sync"))
import sofle_flash  # noqa: E402
import sofle_sync  # noqa: E402


def make_uf2(num_blocks: int = 4, family_id: int = sofle_flash.RP2040_FAMILY_ID, with_family: bool = True) -> bytes:
    blocks = []
    flags = sofle_flash.UF2_FLAG_FAMILY_ID_PRESENT if with_family else 0
    for i in range(num_blocks):
        blk = bytearray(512)
        struct.pack_into(
            "<IIIIIIII",
            blk,
            0,
            sofle_flash.UF2_MAGIC_START0,
            sofle_flash.UF2_MAGIC_START1,
            flags,
            0x10000000 + i * 256,
            256,
            i,
            num_blocks,
            family_id if with_family else 256 * num_blocks,
        )
        blk[32 : 32 + 256] = bytes([i & 0xFF]) * 256
        struct.pack_into("<I", blk, 508, sofle_flash.UF2_MAGIC_END)
        blocks.append(bytes(blk))
    return b"".join(blocks)


def make_identify_reply_pkt(side: str, nonce: int, uptime_ms: int, trrs: bool = False) -> bytes:
    pkt = bytearray(32)
    pkt[0] = sofle_sync.CMD_SYNC
    pkt[1:3] = sofle_sync.MAGIC
    pkt[3] = sofle_sync.MSG_IDENTIFY
    pkt[4] = 1 if side == "left" else 0
    pkt[5] = 1 if trrs else 0
    struct.pack_into(">H", pkt, 6, nonce & 0xFFFF)
    struct.pack_into("<I", pkt, 8, uptime_ms)
    return bytes(pkt)


def make_boot_ack_pkt(side: str, accepted: bool, nonce: int) -> bytes:
    pkt = bytearray(32)
    pkt[0] = sofle_sync.CMD_SYNC
    pkt[1:3] = sofle_sync.MAGIC
    pkt[3] = sofle_sync.MSG_BOOTLOADER
    pkt[4] = 1 if side == "left" else 0
    pkt[5] = 1 if accepted else 0
    struct.pack_into(">H", pkt, 6, nonce & 0xFFFF)
    return bytes(pkt)


def make_half_state_noise(is_left: bool) -> bytes:
    pkt = bytearray(32)
    pkt[0] = sofle_sync.CMD_SYNC
    pkt[1:3] = sofle_sync.MAGIC
    pkt[3] = sofle_sync.MSG_HALF_STATE
    pkt[4] = 1 if is_left else 0
    return bytes(pkt)


class FakeClock:
    def __init__(self) -> None:
        self.now = 0.0

    def __call__(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.now += dt


class FakeHidHandle:
    def __init__(self, board_side: str, sim_state: dict) -> None:
        self.board_side = board_side
        self.sim = sim_state
        self.rx_queue = []
        self.closed = False

    def write_report(self, payload: bytes) -> None:
        assert len(payload) == sofle_sync.RAW_EPSIZE
        if self.sim.get("old_firmware", False):
            return
        if payload[0] != sofle_sync.CMD_SYNC or payload[1:3] != sofle_sync.MAGIC:
            return
        msg = payload[3]
        if msg == sofle_sync.MSG_IDENTIFY:
            nonce = (payload[4] << 8) | payload[5]
            # Simulate interleaved MSG_HALF_STATE packet from running sofle_sync.py!
            if self.sim.get("inject_noise", False):
                self.rx_queue.append(b"\x00" + make_half_state_noise(self.board_side == "left"))
            up = self.sim["uptimes"][self.board_side]
            trrs = self.sim.get("trrs", False)
            self.rx_queue.append(b"\x00" + make_identify_reply_pkt(self.board_side, nonce, up, trrs=trrs))
        elif msg == sofle_sync.MSG_BOOTLOADER:
            target = payload[4]
            magic_ok = payload[5:9] == sofle_sync.BOOTLOADER_MAGIC
            my_code = 1 if self.board_side == "left" else 0
            accepted = magic_ok and (target == 2 or target == my_code)
            nonce = (payload[9] << 8) | payload[10]
            self.rx_queue.append(b"\x00" + make_boot_ack_pkt(self.board_side, accepted, nonce))
            if accepted:
                self.sim["boot_pending"][self.board_side] = True

    def read_report_timeout(self, timeout_ms: int = 250):
        if self.rx_queue:
            return self.rx_queue.pop(0)
        return None

    def close(self) -> None:
        self.closed = True


class SofleFlashTests(unittest.TestCase):
    def test_uf2_validation_real_and_synthetic(self):
        real_uf2 = REPO_ROOT / "sofle_pico_default.uf2"
        self.assertTrue(
            real_uf2.is_file(),
            "Compiled sofle_pico_default.uf2 must exist (run 'qmk compile -kb sofle_pico -km default' first)",
        )
        blocks = sofle_flash.validate_uf2_bytes(real_uf2.read_bytes())
        self.assertGreater(blocks, 10)

        good = make_uf2(num_blocks=3)
        self.assertEqual(sofle_flash.validate_uf2_bytes(good), 3)

        with self.assertRaises(ValueError):
            sofle_flash.validate_uf2_bytes(b"")
        with self.assertRaises(ValueError):
            sofle_flash.validate_uf2_bytes(good[:510])
        with self.assertRaises(ValueError):
            bad_family = make_uf2(num_blocks=2, family_id=0x12345678)
            sofle_flash.validate_uf2_bytes(bad_family)

        bad_magic = bytearray(good)
        bad_magic[0] = 0
        with self.assertRaises(ValueError):
            sofle_flash.validate_uf2_bytes(bytes(bad_magic))

        bad_seq = bytearray(good)
        struct.pack_into("<I", bad_seq, 512 + 20, 99)
        with self.assertRaises(ValueError):
            sofle_flash.validate_uf2_bytes(bytes(bad_seq))

    def test_protocol_packets_and_exchange_ignores_noise(self):
        req = sofle_flash.build_identify_packet(0xABCD)
        self.assertEqual(req[:6], bytes([0xF0, ord("S"), ord("P"), 0x03, 0xAB, 0xCD]))

        wrong_nonce = make_identify_reply_pkt("left", 0x1234, 999)
        self.assertIsNone(sofle_flash.parse_identify_reply(wrong_nonce, 0xABCD))
        right_reply = make_identify_reply_pkt("right", 0xABCD, 0x01020304, trrs=True)
        info = sofle_flash.parse_identify_reply(right_reply, 0xABCD)
        self.assertEqual(info, sofle_flash.IdentifyInfo(side="right", trrs_connected=True, uptime_ms=0x01020304))

        boot_req = sofle_flash.build_bootloader_packet("left", 0x55AA)
        self.assertEqual(boot_req[:11], bytes([0xF0, ord("S"), ord("P"), 0x04, 1]) + b"BOOT" + bytes([0x55, 0xAA]))
        ack = sofle_flash.parse_bootloader_ack(make_boot_ack_pkt("left", True, 0x55AA), 0x55AA)
        self.assertEqual(ack, ("left", True))

        sim = {"uptimes": {"left": 50000}, "boot_pending": {}, "inject_noise": True}
        dev = FakeHidHandle("left", sim)
        got = sofle_flash.exchange_report(
            dev,
            sofle_flash.build_identify_packet(0x2233),
            lambda pkt: sofle_flash.parse_identify_reply(pkt, 0x2233),
            timeout_s=0.5,
        )
        self.assertEqual(got, sofle_flash.IdentifyInfo(side="left", trrs_connected=False, uptime_ms=50000))

    def test_win32_drive_discovery_and_error_mode_restore(self):
        with tempfile.TemporaryDirectory() as tmp:
            # Map F: -> tmp (valid INFO_UF2.TXT), G: -> empty/not ready, H: -> removable non-UF2
            drive_f = os.path.join(tmp, "drive_f")
            os.makedirs(drive_f)
            with open(os.path.join(drive_f, "INFO_UF2.TXT"), "w") as f:
                f.write("UF2 Bootloader v3.0\nModel: Raspberry Pi RP2\nBoard-ID: RPI-RP2\n")

            err_modes = []
            # Bitmask for C (bit 2), E (bit 4), F (bit 5), G (bit 6), H (bit 7)
            mask = (1 << 2) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7)

            def set_err_mode(m):
                err_modes.append(m)
                return 0

            def get_drive_type(root):
                if root == "C:\\":
                    return 3  # DRIVE_FIXED
                return sofle_flash.DRIVE_REMOVABLE

            def get_vol_info(root, vol_buf, vol_sz, ser, maxc, flags, fs_buf, fs_sz):
                if root == "E:\\":
                    return 0  # not ready
                if root == "F:\\":
                    vol_buf.value = "RPI-RP2"
                    fs_buf.value = "FAT"
                    return 1
                if root in ("G:\\", "H:\\"):
                    vol_buf.value = "USBSTICK"
                    return 1
                return 0

            apis = sofle_flash.Win32DriveApis(
                SetErrorMode=set_err_mode,
                GetLogicalDrives=lambda: mask,
                GetDriveTypeW=get_drive_type,
                GetVolumeInformationW=get_vol_info,
            )

            path_map = {"F:\\": drive_f, "G:\\": os.path.join(tmp, "missing"), "H:\\": tmp}
            mounts = sofle_flash.find_rp2_mounts_win32(
                apis, validator=lambda root: sofle_flash._is_rp2040_uf2_mount(path_map[root])
            )
            self.assertEqual(mounts, ["F:\\"])
            self.assertEqual(err_modes, [sofle_flash.SEM_FAILCRITICALERRORS, 0])

    def test_linux_mount_discovery_and_udisksctl_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            mnt = os.path.join(tmp, "media", "RPI RP2")
            os.makedirs(mnt)
            proc_mounts = os.path.join(tmp, "mounts")
            with open(proc_mounts, "w") as f:
                f.write("proc /proc proc rw 0 0\n")
                f.write(f"/dev/sda1 {mnt.replace(' ', '\\040')} vfat rw 0 0\n")

            # Not mounted as RP2 until INFO_UF2.TXT exists
            self.assertEqual(sofle_flash.find_rp2_mounts_linux(proc_mounts, "/nonexistent/label"), [])

            # Write INFO_UF2.TXT -> detected even with space (\040)
            with open(os.path.join(mnt, "INFO_UF2.TXT"), "w") as f:
                f.write("Board-ID: RPI-RP2\n")
            self.assertEqual(sofle_flash.find_rp2_mounts_linux(proc_mounts, "/nonexistent/label"), [mnt])

            # Test udisksctl auto-mount when unmounted initially
            proc_mounts_empty = os.path.join(tmp, "mounts_empty")
            with open(proc_mounts_empty, "w") as f:
                f.write("")
            fake_by_label = os.path.join(tmp, "by_label_rp2")
            with open(fake_by_label, "w") as f:
                f.write("devnode")
            ran = []

            def fake_run(cmd, **kw):
                ran.append(cmd)
                with open(proc_mounts_empty, "w") as f:
                    f.write(f"/dev/sdb1 {mnt.replace(' ', '\\040')} vfat rw 0 0\n")
                return type("Res", (), {"returncode": 0})()

            found = sofle_flash.find_rp2_mounts_linux(
                proc_mounts_empty,
                fake_by_label,
                auto_mount=True,
                which=lambda name: "/usr/bin/udisksctl" if name == "udisksctl" else None,
                run_cmd=fake_run,
            )
            self.assertEqual(found, [mnt])
            self.assertTrue(ran and ran[0][1] == "mount")

    def test_write_uf2_to_mount_disconnect_semantics(self):
        uf2 = make_uf2(num_blocks=20)  # 10240 bytes -> 3 chunks (4096, 4096, 2048)
        orig_open = sofle_flash.__builtins__["open"] if isinstance(sofle_flash.__builtins__, dict) else open

        with tempfile.TemporaryDirectory() as tmp:
            # 1. Open failure propagates
            with self.assertRaises(OSError):
                sofle_flash.write_uf2_to_mount(os.path.join(tmp, "no_such_dir"), uf2)

            # 2. Normal write succeeds and matches bytes
            sofle_flash.write_uf2_to_mount(tmp, uf2, "test.uf2")
            with open(os.path.join(tmp, "test.uf2"), "rb") as f:
                self.assertEqual(f.read(), uf2)

            # 3. Disconnect (OSError) on final chunk is tolerated
            class DisconnectFile:
                def __init__(self, fail_at_call: int) -> None:
                    self.calls = 0
                    self.fail_at = fail_at_call

                def fileno(self) -> int:
                    return 1

                def write(self, data: bytes) -> int:
                    self.calls += 1
                    if self.calls == self.fail_at:
                        raise OSError(19, "No such device")
                    return len(data)

                def flush(self) -> None:
                    pass

                def close(self) -> None:
                    pass

            # Intercept open inside sofle_flash cleanly
            import unittest.mock as mock

            with mock.patch("builtins.open", return_value=DisconnectFile(fail_at_call=3)):
                with mock.patch("os.fsync"):
                    sofle_flash.write_uf2_to_mount(tmp, uf2, "x.uf2")

            # Early chunk disconnect (chunk 1 of 3) must raise!
            with mock.patch("builtins.open", return_value=DisconnectFile(fail_at_call=1)):
                with self.assertRaises(OSError):
                    sofle_flash.write_uf2_to_mount(tmp, uf2, "x.uf2")

    def test_wsl_unc_parsing_and_cli_defaults(self):
        self.assertEqual(
            sofle_flash.parse_wsl_unc_path(r"\\wsl.localhost\Ubuntu\home\en\qmk_firmware"),
            ("Ubuntu", "/home/en/qmk_firmware"),
        )
        self.assertEqual(
            sofle_flash.parse_wsl_unc_path(r"\\wsl$\Ubuntu-22.04\home\en\qmk_firmware"),
            ("Ubuntu-22.04", "/home/en/qmk_firmware"),
        )
        self.assertIsNone(sofle_flash.parse_wsl_unc_path(r"C:\Users\en\qmk"))

        cmd = sofle_flash.build_windows_wsl_compile_cmd("Ubuntu", "/home/en/qmk_firmware")
        self.assertEqual(cmd[:5], ["wsl.exe", "-d", "Ubuntu", "--", "bash"])
        self.assertIn("qmk compile -kb sofle_pico -km default", cmd[-1])

        default_args = sofle_flash.parse_args([])
        self.assertFalse(default_args.build)
        self.assertEqual(default_args.side, "both")

        build_args = sofle_flash.parse_args(["--build", "--side", "right"])
        self.assertTrue(build_args.build)
        self.assertEqual(build_args.side, "right")

        handoff = sofle_flash.build_wsl_handoff_args(r"\\wsl.localhost\Ubuntu\...\sofle_flash.py", "fw.uf2", "both", 20.0, True)
        self.assertNotIn("--build", handoff)
        self.assertEqual(handoff[-2:], ["win32", "--verbose"])

    def test_sequential_left_then_right_flash_orchestrator(self):
        uf2 = make_uf2(num_blocks=4)
        clock = FakeClock()
        sim = {
            "uptimes": {"left": 45000, "right": 52000},
            "boot_pending": {"left": False, "right": False},
            "mounts": [],
            "flashed": [],
            "inject_noise": True,
            "mount_step": {},
        }

        def discover():
            devs = []
            if not sim["boot_pending"]["left"]:
                devs.append("hid_left")
            if not sim["boot_pending"]["right"]:
                devs.append("hid_right")
            return devs

        def open_dev(path):
            side = "left" if path == "hid_left" else "right"
            return FakeHidHandle(side, sim)

        def find_mounts():
            # Progress bootloader appearance / reboot stages on polls
            for side in ("left", "right"):
                if sim["boot_pending"][side]:
                    if f"RPI_{side}" not in sim["mounts"] and side not in sim["mount_step"]:
                        sim["mount_step"][side] = 1
                        sim["mounts"].append(f"RPI_{side}")
                    elif sim["mount_step"].get(side) == "written":
                        sim["mounts"] = [m for m in sim["mounts"] if m != f"RPI_{side}"]
                        sim["boot_pending"][side] = False
                        sim["uptimes"][side] = 120  # Freshly rebooted uptime!
            return list(sim["mounts"])

        def write_uf2(mount, data, filename):
            sim["flashed"].append((mount, filename, len(data)))
            side = "left" if mount == "RPI_left" else "right"
            sim["mount_step"][side] = "written"

        backend = sofle_flash.FlashBackend(
            discover_paths=discover,
            open_device=open_dev,
            find_rp2_mounts=find_mounts,
            write_uf2=write_uf2,
            sleep=clock.sleep,
            clock=clock,
        )

        ok = sofle_flash.flash_boards(backend, uf2, "sofle_pico_default.uf2", side="both", timeout_s=5.0, verbose=True)
        self.assertTrue(ok)
        self.assertEqual([item[0] for item in sim["flashed"]], ["RPI_left", "RPI_right"])
        self.assertLess(sim["uptimes"]["left"], 1000)
        self.assertLess(sim["uptimes"]["right"], 1000)

    def test_premounted_bootloader_old_firmware_and_trrs_cases(self):
        uf2 = make_uf2(num_blocks=2)

        # Case A: Left already mounted in RPI-RP2, Right running HID -> only Right needs reboot after pre-mount
        clock = FakeClock()
        sim_a = {
            "uptimes": {"left": 0, "right": 30000},
            "boot_pending": {"left": True, "right": False},
            "mounts": ["PRE_MNT"],
            "flashed": [],
            "pre_written": False,
        }

        def find_mounts_a():
            if sim_a["pre_written"] and "PRE_MNT" in sim_a["mounts"]:
                sim_a["mounts"].remove("PRE_MNT")
                sim_a["boot_pending"]["left"] = False
                sim_a["uptimes"]["left"] = 50
            if sim_a["boot_pending"]["right"] and "RIGHT_MNT" not in sim_a["mounts"] and "right_written" not in sim_a:
                sim_a["mounts"].append("RIGHT_MNT")
            if sim_a.get("right_written") and "RIGHT_MNT" in sim_a["mounts"]:
                sim_a["mounts"].remove("RIGHT_MNT")
                sim_a["boot_pending"]["right"] = False
                sim_a["uptimes"]["right"] = 60
            return list(sim_a["mounts"])

        def write_a(mount, data, fn):
            sim_a["flashed"].append(mount)
            if mount == "PRE_MNT":
                sim_a["pre_written"] = True
            else:
                sim_a["right_written"] = True

        backend_a = sofle_flash.FlashBackend(
            discover_paths=lambda: ([] if sim_a["boot_pending"]["left"] else ["left"]) + ([] if sim_a["boot_pending"]["right"] else ["right"]),
            open_device=lambda p: FakeHidHandle(p, sim_a),
            find_rp2_mounts=find_mounts_a,
            write_uf2=write_a,
            sleep=clock.sleep,
            clock=clock,
        )
        self.assertTrue(sofle_flash.flash_boards(backend_a, uf2, side="both", timeout_s=5.0))
        self.assertEqual(sim_a["flashed"], ["PRE_MNT", "RIGHT_MNT"])

        # Case B: Old firmware bootstrap fallback
        clock_b = FakeClock()
        prompts = []
        sim_b = {"old_firmware": True, "uptimes": {"left": 10000, "right": 10000}, "boot_pending": {}, "mounts": [], "flashed": [], "step": 0}

        def prompt_b(side, wait_s):
            prompts.append(side)
            sim_b["mounts"] = [f"MAN_{side}"]
            sim_b["step"] = 1

        def find_b():
            return list(sim_b["mounts"])

        def write_b(mount, data, fn):
            sim_b["flashed"].append(mount)
            sim_b["mounts"] = []
            # Once flashed with new firmware, subsequent re-enumerate responds with low uptime
            sim_b["old_firmware"] = False
            sim_b["uptimes"]["left" if "left" in mount else "right"] = 90

        # Use two devices matching old firmware (first left, second right)
        def open_b(p):
            h = FakeHidHandle(p, sim_b)
            # Only the flashed side runs new firmware until both are updated
            if p == "left" and "MAN_left" not in [x for x in sim_b["flashed"]]:
                h.write_report = lambda payload: None  # type: ignore[method-assign]
            if p == "right" and "MAN_right" not in [x for x in sim_b["flashed"]]:
                h.write_report = lambda payload: None  # type: ignore[method-assign]
            return h

        backend_b = sofle_flash.FlashBackend(
            discover_paths=lambda: ["left", "right"],
            open_device=open_b,
            find_rp2_mounts=find_b,
            write_uf2=write_b,
            sleep=clock_b.sleep,
            clock=clock_b,
            prompt_manual_bootstrap=prompt_b,
        )
        self.assertTrue(sofle_flash.flash_boards(backend_b, uf2, side="both", timeout_s=5.0))
        self.assertEqual(prompts, ["left", "right"])
        self.assertEqual(sim_b["flashed"], ["MAN_left", "MAN_right"])

        # Case C: TRRS connected (only Left attached via USB, Right connected over TRRS -> succeeds with note)
        clock_c = FakeClock()
        sim_c = {"uptimes": {"left": 8000}, "boot_pending": {"left": False}, "mounts": [], "flashed": [], "trrs": True, "written": False}

        def find_c():
            if sim_c["boot_pending"]["left"] and not sim_c["written"] and "TRRS_MNT" not in sim_c["mounts"]:
                sim_c["mounts"].append("TRRS_MNT")
            if sim_c["written"] and "TRRS_MNT" in sim_c["mounts"]:
                sim_c["mounts"].remove("TRRS_MNT")
                sim_c["boot_pending"]["left"] = False
                sim_c["uptimes"]["left"] = 100
            return list(sim_c["mounts"])

        def write_c(m, d, f):
            sim_c["flashed"].append(m)
            sim_c["written"] = True

        backend_c = sofle_flash.FlashBackend(
            discover_paths=lambda: [] if sim_c["boot_pending"]["left"] else ["left"],
            open_device=lambda p: FakeHidHandle(p, sim_c),
            find_rp2_mounts=find_c,
            write_uf2=write_c,
            sleep=clock_c.sleep,
            clock=clock_c,
        )
        self.assertTrue(sofle_flash.flash_boards(backend_c, uf2, side="both", timeout_s=5.0))
        self.assertEqual(sim_c["flashed"], ["TRRS_MNT"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
