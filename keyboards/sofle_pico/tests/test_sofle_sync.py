#!/usr/bin/env python3
"""Unit tests for sofle_sync.py (descriptor parsing, framing, pairing, relay, HA webhook/REST, hidraw, win32, hidapi)."""

import ctypes
import io
import json
import os
import sys
import tempfile
import threading
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "keyboards/sofle_pico/keymaps/default/host_sync"))
import sofle_sync  # noqa: E402


class FakeDev:
    def __init__(self, key: str):
        self.key = key
        self.written = []
        self.closed = False

    def write_report(self, payload: bytes) -> None:
        assert len(payload) == sofle_sync.RAW_EPSIZE
        self.written.append(payload)

    def close(self) -> None:
        self.closed = True


def make_half_state(is_left: bool, lower: bool = False, upper: bool = False, rgb_changed: bool = False, mods: int = 0) -> bytes:
    pkt = bytearray(32)
    pkt[0] = sofle_sync.CMD_SYNC
    pkt[1:3] = sofle_sync.MAGIC
    pkt[3] = sofle_sync.MSG_HALF_STATE
    pkt[4] = 1 if is_left else 0
    flags = 0
    if lower:
        flags |= 0x01
    if upper:
        flags |= 0x02
    if rgb_changed:
        flags |= 0x08
    pkt[5] = flags
    pkt[6] = mods
    return bytes(pkt)


class SofleSyncTests(unittest.TestCase):
    def test_report_descriptor_detection(self):
        raw_desc = bytes([0x06, 0x60, 0xFF, 0x09, 0x61, 0xA1, 0x01, 0xC0])
        kbd_desc = bytes([0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0xC0])
        shared_desc = bytes([0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0xC0])
        self.assertTrue(sofle_sync.is_qmk_raw_hid_descriptor(raw_desc))
        self.assertFalse(sofle_sync.is_qmk_raw_hid_descriptor(kbd_desc))
        self.assertFalse(sofle_sync.is_qmk_raw_hid_descriptor(shared_desc))

    def test_report_normalization(self):
        p32 = b"\xF0SP\x02" + b"\x01" + b"\x00" * 27
        self.assertEqual(sofle_sync.normalize_raw_report(p32), p32)
        self.assertEqual(sofle_sync.normalize_raw_report(b"\x00" + p32), p32)
        self.assertIsNone(sofle_sync.normalize_raw_report(b"\x01" + p32))
        self.assertIsNone(sofle_sync.normalize_raw_report(b"\x00" * 10))

    def test_backend_resolution(self):
        self.assertEqual(sofle_sync.resolve_backend("auto", "linux"), "hidraw")
        self.assertEqual(sofle_sync.resolve_backend("auto", "win32"), "win32")
        self.assertEqual(sofle_sync.resolve_backend("auto", "darwin"), "hidapi")
        self.assertEqual(sofle_sync.resolve_backend("hidapi", "win32"), "hidapi")

    def test_win32_struct_sizes(self):
        self.assertEqual(ctypes.sizeof(sofle_sync.Win32GUID), 16)
        self.assertEqual(ctypes.sizeof(sofle_sync.HIDD_ATTRIBUTES), 12)
        self.assertEqual(ctypes.sizeof(sofle_sync.HIDP_CAPS), 64)
        expected_sp_size = 32 if ctypes.sizeof(ctypes.c_void_p) == 8 else 28
        self.assertEqual(ctypes.sizeof(sofle_sync.SP_DEVICE_INTERFACE_DATA), expected_sp_size)

    def test_win32_discovery_and_overlapped_io(self):
        paths = [
            "\\\\?\\hid#vid_4a54&pid_5350&mi_00#kbd",
            "\\\\?\\hid#vid_4a54&pid_5350&mi_01#raw_right",
            "\\\\?\\hid#vid_1234&pid_5678#other",
            "\\\\?\\hid#vid_4a54&pid_5350&mi_01#raw_left",
        ]
        meta = {
            paths[0]: (sofle_sync.VID, sofle_sync.PID, 0x0001, 0x0006),
            paths[1]: (sofle_sync.VID, sofle_sync.PID, 0xFF60, 0x0061),
            paths[2]: (0x1234, 0x5678, 0xFF60, 0x0061),
            paths[3]: (sofle_sync.VID, sofle_sync.PID, 0xFF60, 0x0061),
        }

        handle_to_path = {}
        next_h = 100
        last_err = 0
        writes = []
        read_queue = [make_half_state(is_left=True, lower=True)]
        closed_handles = []
        canceled = []
        preparsed_freed = []

        def set_err(e):
            nonlocal last_err
            last_err = e

        def get_err():
            return last_err

        def extract_ptr(arg):
            return arg._obj if hasattr(arg, "_obj") else arg

        def hidd_get_guid(guid_ptr):
            g = extract_ptr(guid_ptr)
            g.Data1 = 0x4D1E55B2

        def setupdi_get_class_devs(guid_ptr, enum, hwnd, flags):
            return 9001

        def setupdi_enum(dev_info, dev_data, guid_ptr, idx, if_ptr):
            if idx >= len(paths):
                return 0
            d = extract_ptr(if_ptr)
            d.Flags = idx
            return 1

        def setupdi_detail(dev_info, if_ptr, detail_buf, buf_size, req_ptr, dev_info_data):
            d = extract_ptr(if_ptr)
            p = paths[d.Flags]
            encoded = p.encode("utf-16-le") + b"\x00\x00"
            needed = 4 + len(encoded)
            req = extract_ptr(req_ptr)
            req.value = needed
            if detail_buf is None:
                set_err(122)
                return 0
            detail_cb = 8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 6
            assert int.from_bytes(bytes(detail_buf[:4]), "little") == detail_cb
            ctypes.memmove(ctypes.addressof(detail_buf) + 4, encoded, len(encoded))
            return 1

        def setupdi_destroy(dev_info):
            return 1

        def create_file(path, access, share, sec, disp, flags, tmpl):
            nonlocal next_h
            next_h += 1
            handle_to_path[next_h] = path
            return next_h

        def get_attrs(h, attrs_ptr):
            a = extract_ptr(attrs_ptr)
            vid, pid, _, _ = meta[handle_to_path[h]]
            a.VendorID = vid
            a.ProductID = pid
            return 1

        def get_preparsed(h, pp_ptr):
            pp = extract_ptr(pp_ptr)
            pp.value = h + 5000
            return 1

        def free_preparsed(pp):
            preparsed_freed.append(pp.value if hasattr(pp, "value") else pp)
            return 1

        def get_caps(pp, caps_ptr):
            pp_val = pp.value if hasattr(pp, "value") else pp
            h = pp_val - 5000
            _, _, up, u = meta[handle_to_path[h]]
            c = extract_ptr(caps_ptr)
            c.UsagePage = up
            c.Usage = u
            c.InputReportByteLength = 33
            c.OutputReportByteLength = 33
            return sofle_sync.HIDP_STATUS_SUCCESS

        def write_file(h, buf, length, written_ptr, ov_ptr):
            raw = ctypes.string_at(buf, length)
            writes.append((handle_to_path[h], raw))
            # Test pending completion on first write, synchronous on second
            if len(writes) == 1:
                set_err(sofle_sync.ERROR_IO_PENDING)
                return 0
            extract_ptr(written_ptr).value = length
            return 1

        def read_file(h, buf, length, read_ptr, ov_ptr):
            if read_queue:
                pkt = b"\x00" + read_queue.pop(0)
                ctypes.memmove(buf, pkt, len(pkt))
                extract_ptr(read_ptr).value = len(pkt)
                return 1
            set_err(sofle_sync.ERROR_IO_PENDING)
            return 0

        read_waits = 0

        def wait_single(ev, ms):
            nonlocal read_waits
            if ms == 500:
                return sofle_sync.WAIT_OBJECT_0
            read_waits += 1
            return sofle_sync.WAIT_TIMEOUT

        def overlapped_res(h, ov_ptr, xfer_ptr, bwait):
            extract_ptr(xfer_ptr).value = 33
            return 1

        def cancel_io_ex(h, ov_ptr):
            canceled.append(h)
            return 1

        def close_handle(h):
            closed_handles.append(h)
            return 1

        apis = sofle_sync.Win32HidApis(
            HidD_GetHidGuid=hidd_get_guid,
            HidD_GetAttributes=get_attrs,
            HidD_GetPreparsedData=get_preparsed,
            HidD_FreePreparsedData=free_preparsed,
            HidD_SetNumInputBuffers=lambda h, n: 1,
            HidP_GetCaps=get_caps,
            SetupDiGetClassDevsW=setupdi_get_class_devs,
            SetupDiEnumDeviceInterfaces=setupdi_enum,
            SetupDiGetDeviceInterfaceDetailW=setupdi_detail,
            SetupDiDestroyDeviceInfoList=setupdi_destroy,
            CreateFileW=create_file,
            ReadFile=read_file,
            WriteFile=write_file,
            CloseHandle=close_handle,
            CreateEventW=lambda sec, mr, init, name: 7000 + len(closed_handles) + 1,
            ResetEvent=lambda ev: 1,
            WaitForSingleObject=wait_single,
            GetOverlappedResult=overlapped_res,
            CancelIoEx=cancel_io_ex,
            get_last_error=get_err,
        )

        found = sofle_sync.discover_win32_hid_devices(apis)
        self.assertEqual(
            found,
            [
                (paths[3], 33, 33),
                (paths[1], 33, 33),
            ],
        )
        self.assertEqual(len(preparsed_freed), 3)  # kbd, raw_right, raw_left (non-VID skipped early)

        dev = sofle_sync.Win32HidDevice(apis, found[0][0], 33, 33)
        ping = sofle_sync.build_ping_packet(True, True, False)
        dev.write_report(ping)  # hits ERROR_IO_PENDING + WaitForSingleObject + GetOverlappedResult
        dev.write_report(ping)  # synchronous completion
        self.assertEqual(writes[0][1], b"\x00" + ping)
        self.assertEqual(writes[1][1], b"\x00" + ping)

        received = []
        stop_ev = threading.Event()

        def on_pkt(key, raw):
            received.append((key, sofle_sync.normalize_raw_report(raw)))
            stop_ev.set()

        dev.read_loop(stop_ev, on_pkt)
        self.assertEqual(len(received), 1)
        self.assertEqual(received[0], (found[0][0], make_half_state(is_left=True, lower=True)))

        # Test synchronous read_report(timeout_ms) for flasher helper: timeout + cancel + data
        cancel_before = len(canceled)
        # No items left in read_queue -> ReadFile returns ERROR_IO_PENDING, wait returns WAIT_TIMEOUT
        wait_res_override = [sofle_sync.WAIT_TIMEOUT]

        def wait_single_custom(ev, ms):
            if wait_res_override:
                return wait_res_override[0]
            return sofle_sync.WAIT_TIMEOUT

        apis.WaitForSingleObject = wait_single_custom
        apis.GetOverlappedResult = lambda h, ov, xfer, bw: 0  # canceled, 0 bytes
        self.assertIsNone(dev.read_report(timeout_ms=50))
        self.assertEqual(len(canceled), cancel_before + 1)

        # Next call: data queued synchronously
        reply_pkt = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_IDENTIFY, 1, 0]) + b"\x00" * 26
        read_queue.append(reply_pkt)
        self.assertEqual(sofle_sync.normalize_raw_report(dev.read_report(timeout_ms=50)), reply_pkt)

        dev.close()
        self.assertTrue(len(canceled) >= cancel_before + 2)

    def test_pairing_and_relay_and_disconnect(self):
        coord = sofle_sync.BridgeCoordinator(verbose=False)
        d1 = FakeDev("dev1")
        d2 = FakeDev("dev2")

        coord.register_device("dev1", d1)
        coord.register_device("dev2", d2)
        self.assertEqual(d1.written[-1][3:7], bytes([sofle_sync.MSG_HOST_PING, 0, 1, 0]))
        self.assertEqual(d2.written[-1][3:7], bytes([sofle_sync.MSG_HOST_PING, 0, 1, 0]))

        via_pkt = b"\x01" + b"\x00" * 31
        coord.handle_packet("dev1", via_pkt)
        self.assertIsNone(coord.sides["dev1"])

        id_pkt = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_IDENTIFY, 1]) + b"\x00" * 27
        boot_pkt = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_BOOTLOADER, 1, 1]) + b"\x00" * 27
        d2_written_before = len(d2.written)
        coord.handle_packet("dev1", id_pkt)
        coord.handle_packet("dev1", boot_pkt)
        self.assertIsNone(coord.sides["dev1"])
        self.assertEqual(len(d2.written), d2_written_before)

        coord.handle_packet("dev1", make_half_state(is_left=True))
        self.assertEqual(coord.sides["dev1"], "left")
        self.assertFalse(coord.paired)

        right_reply = make_half_state(is_left=False)
        coord.handle_packet("dev2", right_reply)
        self.assertEqual(coord.sides["dev2"], "right")
        self.assertTrue(coord.paired)
        self.assertIn(right_reply, d1.written)
        self.assertEqual(d1.written[-1][3:7], bytes([sofle_sync.MSG_HOST_PING, 1, 1, 0]))
        self.assertEqual(d2.written[-1][3:7], bytes([sofle_sync.MSG_HOST_PING, 1, 1, 1]))

        d2.written.clear()
        lower_press = make_half_state(is_left=True, lower=True, mods=0x02)
        coord.handle_packet("dev1", b"\x00" + lower_press)
        self.assertEqual(d2.written, [lower_press])

        d1.written.clear()
        upper_press = make_half_state(is_left=False, upper=True, rgb_changed=True)
        coord.handle_packet("dev2", upper_press)
        self.assertEqual(d1.written, [upper_press])

        d1.written.clear()
        coord.unregister_device("dev2")
        self.assertFalse(coord.paired)
        self.assertEqual(d1.written[-1][3:7], bytes([sofle_sync.MSG_HOST_PING, 0, 0, 0]))
        self.assertTrue(d2.closed)

    def test_linux_sysfs_discovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            raw_dev = os.path.join(tmp, "hidraw2", "device")
            os.makedirs(raw_dev)
            with open(os.path.join(raw_dev, "uevent"), "w") as f:
                f.write("HID_ID=0003:00004A54:00005350\n")
            with open(os.path.join(raw_dev, "report_descriptor"), "wb") as f:
                f.write(bytes([0x06, 0x60, 0xFF, 0x09, 0x61, 0xA1, 0x01, 0xC0]))

            kbd_dev = os.path.join(tmp, "hidraw0", "device")
            os.makedirs(kbd_dev)
            with open(os.path.join(kbd_dev, "uevent"), "w") as f:
                f.write("HID_ID=0003:00004A54:00005350\n")
            with open(os.path.join(kbd_dev, "report_descriptor"), "wb") as f:
                f.write(bytes([0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0xC0]))

            other_dev = os.path.join(tmp, "hidraw5", "device")
            os.makedirs(other_dev)
            with open(os.path.join(other_dev, "uevent"), "w") as f:
                f.write("HID_ID=0003:00001234:00005678\n")
            with open(os.path.join(other_dev, "report_descriptor"), "wb") as f:
                f.write(bytes([0x06, 0x60, 0xFF, 0x09, 0x61, 0xA1, 0x01, 0xC0]))

            found = sofle_sync.discover_linux_hidraw_paths(os.path.join(tmp, "hidraw*"))
            self.assertEqual(found, ["/dev/hidraw2"])

    def test_hidapi_discovery_and_wrapper(self):
        writes = []

        class MockHidDevice:
            def open_path(self, path):
                self.path = path

            def set_nonblocking(self, nb):
                self.nb = nb

            def write(self, data):
                writes.append(bytes(data))
                return len(data)

            def read(self, n, timeout_ms=0):
                return [0x00] + list(make_half_state(is_left=True))

            def close(self):
                pass

        class MockHidModule:
            @staticmethod
            def enumerate(vid, pid):
                assert (vid, pid) == (sofle_sync.VID, sofle_sync.PID)
                return [
                    {"usage_page": 0x0001, "usage": 0x0006, "path": b"\\\\?\\hid#kbd"},
                    {"usage_page": 0xFF60, "usage": 0x0061, "path": b"\\\\?\\hid#right"},
                    {"usage_page": 0xFF60, "usage": 0x0061, "path": b"\\\\?\\hid#left"},
                ]

            device = MockHidDevice

        found = sofle_sync.discover_hidapi_paths(MockHidModule)
        self.assertEqual([k for k, _ in found], ["\\\\?\\hid#left", "\\\\?\\hid#right"])
        wrapper = sofle_sync.HidapiDeviceWrapper(MockHidModule, found[0][1])
        ping = sofle_sync.build_ping_packet(True, True, False)
        wrapper.write_report(ping)
        self.assertEqual(writes[-1], b"\x00" + ping)
        self.assertEqual(sofle_sync.normalize_raw_report(wrapper.read_report()), make_half_state(is_left=True))

    def test_parse_host_action(self):
        pkt_left = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_HOST_ACTION, 1, 1, 42]) + b"\x00" * 25
        pkt_right = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_HOST_ACTION, 0, 1, 7]) + b"\x00" * 25
        self.assertEqual(sofle_sync.parse_host_action(pkt_left), ("left", 1, 42))
        self.assertEqual(sofle_sync.parse_host_action(pkt_right), ("right", 1, 7))
        self.assertIsNone(sofle_sync.parse_host_action(b"\x00" * 10))
        self.assertIsNone(sofle_sync.parse_host_action(make_half_state(is_left=True)))
        bad_cmd = b"\x01" + pkt_left[1:]
        bad_magic = b"\xF0XX" + pkt_left[3:]
        self.assertIsNone(sofle_sync.parse_host_action(bad_cmd))
        self.assertIsNone(sofle_sync.parse_host_action(bad_magic))

    def test_host_action_routing_without_peer_relay(self):
        actions = []
        coord = sofle_sync.BridgeCoordinator(verbose=False, action_handler=lambda s, a, q: actions.append((s, a, q)))
        d1 = FakeDev("dev1")
        d2 = FakeDev("dev2")
        d3 = FakeDev("dev3")

        coord.register_device("dev1", d1)
        coord.register_device("dev2", d2)
        coord.handle_packet("dev1", make_half_state(is_left=True))
        coord.handle_packet("dev2", make_half_state(is_left=False))
        self.assertTrue(coord.paired)

        d1_before = len(d1.written)
        d2_before = len(d2.written)
        act_pkt = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_HOST_ACTION, 1, 1, 9]) + b"\x00" * 25
        coord.handle_packet("dev1", b"\x00" + act_pkt)
        self.assertEqual(actions, [("left", 1, 9)])
        self.assertEqual(len(d1.written), d1_before)
        self.assertEqual(len(d2.written), d2_before)

        # Works for a single registered device (TRRS master / standalone) without altering side/role state
        coord.register_device("dev3", d3)
        self.assertIsNone(coord.sides["dev3"])
        act_pkt_r = bytes([sofle_sync.CMD_SYNC, *sofle_sync.MAGIC, sofle_sync.MSG_HOST_ACTION, 0, 1, 10]) + b"\x00" * 25
        coord.handle_packet("dev3", act_pkt_r)
        self.assertEqual(actions, [("left", 1, 9), ("right", 1, 10)])
        self.assertIsNone(coord.sides["dev3"])

        # Unregistered source device is ignored
        coord.handle_packet("ghost", act_pkt)
        self.assertEqual(len(actions), 2)

    def test_load_ha_config_precedence_and_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            missing_path = os.path.join(tmp, "missing.json")
            cfg_default = sofle_sync.load_ha_config(config_path=missing_path, env={})
            self.assertEqual(cfg_default.base_url, "https://home-assistant.zuul-diphda.ts.net")
            self.assertEqual(cfg_default.webhook_id, "toggle_hex_lights")
            self.assertEqual(cfg_default.token, "")
            self.assertEqual(cfg_default.entity_id, "light.h6061")
            self.assertEqual(cfg_default.timeout_s, 5.0)

            cfg_file = os.path.join(tmp, "ha_config.json")
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump(
                    {
                        "base_url": "https://ha.example.ts.net/",
                        "webhook_id": "",
                        "token": "file-token",
                        "entity_id": "automation.toggle_hex_lights",
                        "timeout_s": 2.5,
                    },
                    f,
                )
            loaded = sofle_sync.load_ha_config(config_path=cfg_file, env={})
            self.assertEqual(loaded.base_url, "https://ha.example.ts.net")
            self.assertEqual(loaded.webhook_id, "")
            self.assertEqual(loaded.token, "file-token")
            self.assertEqual(loaded.entity_id, "automation.toggle_hex_lights")
            self.assertEqual(loaded.timeout_s, 2.5)

            overridden = sofle_sync.load_ha_config(
                config_path=cfg_file,
                cli_url="https://cli.ts.net/",
                cli_webhook_id="cli-hook",
                env={
                    "SOFLE_HA_URL": "https://env.ts.net/",
                    "SOFLE_HA_WEBHOOK_ID": "env-hook",
                    "SOFLE_HA_TOKEN": "env-token",
                    "SOFLE_HA_ENTITY_ID": "light.env_hex",
                    "SOFLE_HA_TIMEOUT": "0.1",
                },
            )
            self.assertEqual(overridden.base_url, "https://cli.ts.net")
            self.assertEqual(overridden.webhook_id, "cli-hook")
            self.assertEqual(overridden.token, "env-token")
            self.assertEqual(overridden.entity_id, "light.env_hex")
            self.assertEqual(overridden.timeout_s, 0.5)

            bad_json = os.path.join(tmp, "bad.json")
            with open(bad_json, "w", encoding="utf-8") as f:
                f.write("{invalid json")
            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                fallback = sofle_sync.load_ha_config(config_path=bad_json, env={})
            self.assertEqual(fallback.webhook_id, "toggle_hex_lights")
            self.assertIn("Failed to read Home Assistant config", err_buf.getvalue())

    def test_build_ha_request_webhook_and_rest_fallbacks(self):
        wh_cfg = sofle_sync.HomeAssistantConfig(
            base_url="https://home-assistant.zuul-diphda.ts.net/",
            webhook_id="my secret/hook",
            entity_id="light.h6061",
        )
        req, display = sofle_sync.build_ha_request(wh_cfg, side="left")
        self.assertEqual(req.full_url, "https://home-assistant.zuul-diphda.ts.net/api/webhook/my%20secret%2Fhook")
        self.assertEqual(req.get_method(), "POST")
        self.assertNotIn("Authorization", {k.title(): v for k, v in req.header_items()})
        self.assertEqual(display, "https://home-assistant.zuul-diphda.ts.net/api/webhook/<configured>")
        self.assertNotIn("my secret", display)
        body = json.loads(req.data.decode("utf-8"))
        self.assertEqual(
            body,
            {"source": "sofle_pico", "action": "toggle_hex_lights", "side": "left", "entity_id": "light.h6061"},
        )

        rest_light_cfg = sofle_sync.HomeAssistantConfig(
            base_url="https://home-assistant.zuul-diphda.ts.net",
            webhook_id="",
            token="super-secret-tok",
            entity_id="light.h6061",
        )
        req_l, disp_l = sofle_sync.build_ha_request(rest_light_cfg, side="right")
        self.assertEqual(req_l.full_url, "https://home-assistant.zuul-diphda.ts.net/api/services/light/toggle")
        self.assertEqual(req_l.get_header("Authorization"), "Bearer super-secret-tok")
        self.assertEqual(json.loads(req_l.data.decode("utf-8")), {"entity_id": "light.h6061"})
        self.assertNotIn("super-secret-tok", disp_l)

        rest_auto_cfg = sofle_sync.HomeAssistantConfig(
            base_url="https://home-assistant.zuul-diphda.ts.net",
            webhook_id="",
            token="super-secret-tok",
            entity_id="automation.toggle_hex_lights",
        )
        req_a, _ = sofle_sync.build_ha_request(rest_auto_cfg, side="cli")
        self.assertEqual(req_a.full_url, "https://home-assistant.zuul-diphda.ts.net/api/services/automation/trigger")
        self.assertEqual(json.loads(req_a.data.decode("utf-8")), {"entity_id": "automation.toggle_hex_lights"})

        with self.assertRaises(ValueError):
            sofle_sync.build_ha_request(sofle_sync.HomeAssistantConfig(webhook_id="", token=""), side="left")
        with self.assertRaises(ValueError):
            sofle_sync.build_ha_request(sofle_sync.HomeAssistantConfig(base_url="", webhook_id="abc"), side="left")

    def test_ha_dispatcher_async_reload_errors_and_cli(self):
        class FakeResp:
            def __init__(self, status: int):
                self.status = status

            def __enter__(self):
                return self

            def __exit__(self, exc_type, exc, tb):
                return False

        with tempfile.TemporaryDirectory() as tmp:
            cfg_file = os.path.join(tmp, "ha_config.json")
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"base_url": "https://ha.local", "webhook_id": "hook_one"}, f)

            calls = []
            done_ev = threading.Event()
            main_ident = threading.get_ident()

            def mock_opener(req, timeout=0):
                calls.append((req.full_url, timeout, threading.get_ident(), req.data))
                done_ev.set()
                return FakeResp(200)

            disp = sofle_sync.HomeAssistantActionDispatcher(config_path=cfg_file, verbose=True, opener=mock_opener)
            disp.dispatch_async("left", 99, 1)  # unknown action id ignored
            self.assertEqual(calls, [])

            disp.dispatch_async("left", sofle_sync.HOST_ACTION_HA_HEX_TOGGLE, 2)
            self.assertTrue(done_ev.wait(timeout=2.0))
            self.assertEqual(len(calls), 1)
            self.assertEqual(calls[0][0], "https://ha.local/api/webhook/hook_one")
            self.assertNotEqual(calls[0][2], main_ident)

            # Live reload after updating ha_config.json
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"base_url": "https://ha.local", "webhook_id": "hook_two"}, f)
            self.assertTrue(disp.trigger_hex_toggle(side="right"))
            self.assertEqual(calls[-1][0], "https://ha.local/api/webhook/hook_two")

            # HTTP and URL failures return False cleanly without raising
            def fail_http(req, timeout=0):
                raise urllib.error.HTTPError(req.full_url, 404, "Not Found", {}, None)

            def fail_url(req, timeout=0):
                raise urllib.error.URLError("timed out")

            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                self.assertFalse(
                    sofle_sync.HomeAssistantActionDispatcher(config_path=cfg_file, opener=fail_http).trigger_hex_toggle()
                )
                self.assertFalse(
                    sofle_sync.HomeAssistantActionDispatcher(config_path=cfg_file, opener=fail_url).trigger_hex_toggle()
                )
            self.assertIn("HTTP 404", err_buf.getvalue())
            self.assertIn("timed out", err_buf.getvalue())
            self.assertNotIn("hook_two", err_buf.getvalue())

            # CLI --test-hex-toggle exit codes and secret non-leakage
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"base_url": "https://ha.local", "webhook_id": "ultra_secret_hook_val"}, f)
            out_buf = io.StringIO()
            with mock.patch.object(urllib.request, "urlopen", return_value=FakeResp(200)), mock.patch.object(
                sys, "stdout", out_buf
            ):
                rc_ok = sofle_sync.main(["--ha-config", cfg_file, "--test-hex-toggle", "--verbose"])
            self.assertEqual(rc_ok, 0)
            self.assertNotIn("ultra_secret_hook_val", out_buf.getvalue())

            err_cli = io.StringIO()
            with mock.patch.object(
                urllib.request, "urlopen", side_effect=urllib.error.URLError("connection refused")
            ), mock.patch.object(sys, "stderr", err_cli):
                rc_fail = sofle_sync.main(["--ha-config", cfg_file, "--test-hex-toggle"])
            self.assertEqual(rc_fail, 1)
            self.assertNotIn("ultra_secret_hook_val", err_cli.getvalue())

    def test_win32_audio_com_struct_layouts_and_guid(self):
        g = sofle_sync.make_win32_guid("{BCDE0395-E52F-467C-8E3D-C4579291692E}")
        self.assertEqual(g.Data1, 0xBCDE0395)
        self.assertEqual(g.Data2, 0xE52F)
        self.assertEqual(g.Data3, 0x467C)
        self.assertEqual(bytes(g.Data4), bytes.fromhex("8E3DC4579291692E"))
        self.assertEqual(ctypes.sizeof(sofle_sync.Win32PROPERTYKEY), 20)
        expected_pv_size = 24 if ctypes.sizeof(ctypes.c_void_p) == 8 else 16
        self.assertEqual(ctypes.sizeof(sofle_sync.Win32PROPVARIANT), expected_pv_size)

    def test_audio_endpoint_matching_and_selection(self):
        ep_steam = sofle_sync.AudioEndpoint(device_id="{id-steam}", friendly_name="Steam Streaming Speakers (Steam)", device_desc="Steam")
        ep_spk = sofle_sync.AudioEndpoint(device_id="{id-spk}", friendly_name="Speakers (Realtek(R) Audio)", device_desc="Speakers")
        ep_hs = sofle_sync.AudioEndpoint(device_id="{id-hs}", friendly_name="Wireless Headset (HyperX Cloud III)", device_desc="Wireless Headset")
        ep_mon = sofle_sync.AudioEndpoint(device_id="{id-mon}", friendly_name="DELL U2723QE (NVIDIA High Definition Audio)", device_desc="DELL U2723QE")
        endpoints = [ep_steam, ep_spk, ep_hs, ep_mon]

        # Prefix match ("Speakers (...)") beats substring match ("Steam Streaming Speakers")
        self.assertEqual(sofle_sync.match_audio_endpoint("Speakers", endpoints), ep_spk)
        self.assertEqual(sofle_sync.match_audio_endpoint("wireless headset", endpoints), ep_hs)
        self.assertEqual(sofle_sync.match_audio_endpoint("{id-mon}", endpoints), ep_mon)

        # Toggle Wireless Headset -> Speakers
        nxt, missing = sofle_sync.choose_next_audio_endpoint(endpoints, "{id-hs}", ("Wireless Headset", "Speakers"))
        self.assertEqual(nxt, ep_spk)
        self.assertEqual(missing, [])

        # Toggle Speakers -> Wireless Headset
        nxt, missing = sofle_sync.choose_next_audio_endpoint(endpoints, "{id-spk}", ("Wireless Headset", "Speakers"))
        self.assertEqual(nxt, ep_hs)
        self.assertEqual(missing, [])

        # Current default is third device -> switches to first target (Wireless Headset)
        nxt, missing = sofle_sync.choose_next_audio_endpoint(endpoints, "{id-mon}", ("Wireless Headset", "Speakers"))
        self.assertEqual(nxt, ep_hs)
        self.assertEqual(missing, [])

        # Missing targets reported cleanly
        nxt, missing = sofle_sync.choose_next_audio_endpoint([ep_mon], "{id-mon}", ("Wireless Headset", "Speakers"))
        self.assertIsNone(nxt)
        self.assertEqual(missing, ["Wireless Headset", "Speakers"])

    def test_load_audio_config_precedence_and_roles(self):
        with tempfile.TemporaryDirectory() as tmp:
            missing_path = os.path.join(tmp, "missing_audio.json")
            cfg_def = sofle_sync.load_audio_config(config_path=missing_path, env={})
            self.assertEqual(cfg_def.devices, ("Wireless Headset", "Speakers"))
            self.assertEqual(cfg_def.roles, ("console", "multimedia"))
            self.assertNotIn("communications", cfg_def.roles)

            cfg_file = os.path.join(tmp, "audio_config.json")
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"devices": ["Speakers", "Headphones"], "roles": ["multimedia"]}, f)
            loaded = sofle_sync.load_audio_config(config_path=cfg_file, env={})
            self.assertEqual(loaded.devices, ("Speakers", "Headphones"))
            self.assertEqual(loaded.roles, ("multimedia",))

            overridden = sofle_sync.load_audio_config(
                config_path=cfg_file,
                cli_devices="DAC,Wireless Headset",
                include_comms=True,
                env={
                    "SOFLE_AUDIO_DEVICES": "EnvA,EnvB",
                    "SOFLE_AUDIO_ROLES": "console,multimedia",
                },
            )
            self.assertEqual(overridden.devices, ("DAC", "Wireless Headset"))
            self.assertEqual(overridden.roles, ("console", "multimedia", "communications"))

            bad_json = os.path.join(tmp, "bad_audio.json")
            with open(bad_json, "w", encoding="utf-8") as f:
                f.write("{bad")
            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                fallback = sofle_sync.load_audio_config(config_path=bad_json, env={})
            self.assertEqual(fallback.devices, ("Wireless Headset", "Speakers"))
            self.assertEqual(fallback.roles, ("console", "multimedia"))
            self.assertIn("Failed to read audio config", err_buf.getvalue())

    def test_audio_swap_dispatcher_router_and_cli(self):
        class MockAudioBackend:
            def __init__(self, endpoints, default_id, comms_id="{id-comms}"):
                self.endpoints = list(endpoints)
                self.default_id = default_id
                self.comms_id = comms_id
                self.calls = []
                self.swap_events = []

            def list_active_render_endpoints(self):
                return list(self.endpoints)

            def get_default_render_endpoint_id(self, role: int = 0):
                return self.comms_id if role == 2 else self.default_id

            def set_default_endpoint(self, device_id: str, roles):
                self.calls.append((device_id, tuple(roles)))
                if 0 in roles or 1 in roles:
                    self.default_id = device_id
                if 2 in roles:
                    self.comms_id = device_id
                self.swap_events.append((device_id, tuple(roles)))

        ep_hs = sofle_sync.AudioEndpoint("{id-hs}", "Wireless Headset (HyperX)", "Wireless Headset")
        ep_spk = sofle_sync.AudioEndpoint("{id-spk}", "Speakers (Realtek)", "Speakers")
        ep_comms = sofle_sync.AudioEndpoint("{id-comms}", "Headset Earphone (Comms)", "Headset Earphone")
        backend = MockAudioBackend([ep_hs, ep_spk, ep_comms], default_id="{id-hs}", comms_id="{id-comms}")

        with tempfile.TemporaryDirectory() as tmp:
            cfg_file = os.path.join(tmp, "audio_config.json")
            disp = sofle_sync.AudioSwapDispatcher(config_path=cfg_file, verbose=True, backend=backend)

            # First swap: Headset -> Speakers with Default Playback ONLY (roles 0, 1; comms untouched)
            self.assertTrue(disp.swap_audio_output(side="left"))
            self.assertEqual(backend.calls[-1], ("{id-spk}", (0, 1)))
            self.assertEqual(backend.default_id, "{id-spk}")
            self.assertEqual(backend.comms_id, "{id-comms}")

            # Second swap via async HostActionRouter: Speakers -> Wireless Headset
            ha_calls = []

            class FakeHaDispatcher:
                def dispatch_async(self, side: str, action_id: int, seq: int) -> None:
                    ha_calls.append((side, action_id, seq))

            done_ev = threading.Event()
            orig_set = backend.set_default_endpoint

            def wrapped_set(dev_id, roles):
                orig_set(dev_id, roles)
                done_ev.set()

            backend.set_default_endpoint = wrapped_set
            router = sofle_sync.HostActionRouter(ha_dispatcher=FakeHaDispatcher(), audio_dispatcher=disp, verbose=True)

            router.dispatch_async("left", sofle_sync.HOST_ACTION_HA_HEX_TOGGLE, 1)
            self.assertEqual(ha_calls, [("left", sofle_sync.HOST_ACTION_HA_HEX_TOGGLE, 1)])

            router.dispatch_async("left", sofle_sync.HOST_ACTION_AUDIO_SWAP, 2)
            self.assertTrue(done_ev.wait(timeout=2.0))
            self.assertEqual(backend.default_id, "{id-hs}")
            self.assertEqual(backend.comms_id, "{id-comms}")

            # Live reload of audio_config.json (roles including communications)
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"devices": ["Wireless Headset", "Speakers"], "roles": ["console", "multimedia", "communications"]}, f)
            backend.set_default_endpoint = orig_set
            self.assertTrue(disp.swap_audio_output(side="cli"))
            self.assertEqual(backend.calls[-1], ("{id-spk}", (0, 1, 2)))
            self.assertEqual(backend.comms_id, "{id-spk}")

            # Non-Windows / missing backend fails gracefully
            no_win = sofle_sync.AudioSwapDispatcher(config_path=cfg_file, backend=None)
            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                self.assertFalse(no_win.swap_audio_output(side="cli"))
            self.assertIn("Windows", err_buf.getvalue())

            # Only one matching device already default -> diagnostic False
            single_backend = MockAudioBackend([ep_hs], default_id="{id-hs}")
            with open(cfg_file, "w", encoding="utf-8") as f:
                json.dump({"devices": ["Wireless Headset", "Speakers"], "roles": ["console", "multimedia"]}, f)
            single_disp = sofle_sync.AudioSwapDispatcher(config_path=cfg_file, backend=single_backend)
            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                self.assertFalse(single_disp.swap_audio_output(side="cli"))
            self.assertIn("Missing: Speakers", err_buf.getvalue())

            # Non-Windows default backend is None cleanly
            with mock.patch.object(sys, "platform", "linux"):
                linux_def = sofle_sync.AudioSwapDispatcher(config_path=cfg_file)
            self.assertIsNone(linux_def._backend)

            # CLI --list-audio-devices and --test-audio-swap
            out_buf = io.StringIO()
            with mock.patch.object(sys, "platform", "win32"), mock.patch.object(
                sofle_sync, "WindowsCoreAudioBackend", return_value=backend
            ), mock.patch.object(sys, "stdout", out_buf):
                rc_list = sofle_sync.main(["--list-audio-devices"])
            self.assertEqual(rc_list, 0)
            self.assertIn("Speakers (Realtek) [DEFAULT, COMMS]", out_buf.getvalue())
            self.assertIn("Wireless Headset (HyperX)", out_buf.getvalue())

            out_buf = io.StringIO()
            with mock.patch.object(sys, "platform", "win32"), mock.patch.object(
                sofle_sync, "WindowsCoreAudioBackend", return_value=backend
            ), mock.patch.object(sys, "stdout", out_buf):
                rc_swap = sofle_sync.main(["--audio-config", cfg_file, "--test-audio-swap", "--verbose"])
            self.assertEqual(rc_swap, 0)
            self.assertEqual(backend.default_id, "{id-hs}")

    def test_host_audio_status_detection_and_broadcast(self):
        pkt_hs = sofle_sync.build_host_status_packet(sofle_sync.HOST_AUDIO_HEADSET)
        self.assertEqual(len(pkt_hs), sofle_sync.RAW_EPSIZE)
        self.assertEqual(pkt_hs[0], sofle_sync.CMD_SYNC)
        self.assertEqual(pkt_hs[1:3], sofle_sync.MAGIC)
        self.assertEqual(pkt_hs[3], sofle_sync.MSG_HOST_STATUS)
        self.assertEqual(pkt_hs[4], sofle_sync.HOST_AUDIO_HEADSET)

        self.assertEqual(sofle_sync.classify_audio_device_name("Wireless Headset (HyperX)"), sofle_sync.HOST_AUDIO_HEADSET)
        self.assertEqual(sofle_sync.classify_audio_device_name("WH-1000XM5 Headphones"), sofle_sync.HOST_AUDIO_HEADSET)
        self.assertEqual(sofle_sync.classify_audio_device_name("Speakers (Realtek(R) Audio)"), sofle_sync.HOST_AUDIO_SPEAKER)
        self.assertEqual(sofle_sync.classify_audio_device_name("DELL U2723QE (HDMI)"), sofle_sync.HOST_AUDIO_SPEAKER)
        self.assertEqual(sofle_sync.classify_audio_device_name("Unknown Line Out"), sofle_sync.HOST_AUDIO_UNKNOWN)

        ep_hs = sofle_sync.AudioEndpoint("{id-hs}", "Wireless Headset (HyperX)", "Wireless Headset")
        ep_spk = sofle_sync.AudioEndpoint("{id-spk}", "Speakers (Realtek)", "Speakers")
        ep_dac = sofle_sync.AudioEndpoint("{id-dac}", "Focusrite USB Out", "Line Out")
        endpoints = [ep_hs, ep_spk, ep_dac]

        # Standard config order: Wireless Headset, Speakers
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-hs}", ("Wireless Headset", "Speakers")),
            sofle_sync.HOST_AUDIO_HEADSET,
        )
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-spk}", ("Wireless Headset", "Speakers")),
            sofle_sync.HOST_AUDIO_SPEAKER,
        )
        # Reversed target order still classifies by device name cleanly
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-spk}", ("Speakers", "Wireless Headset")),
            sofle_sync.HOST_AUDIO_SPEAKER,
        )
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-hs}", ("Speakers", "Wireless Headset")),
            sofle_sync.HOST_AUDIO_HEADSET,
        )
        # Ambiguous custom target falls back cleanly to slot parity
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-dac}", ("Focusrite", "Speakers")),
            sofle_sync.HOST_AUDIO_HEADSET,
        )
        self.assertEqual(
            sofle_sync.detect_audio_output_state(endpoints, "{id-missing}", ("Wireless Headset", "Speakers")),
            sofle_sync.HOST_AUDIO_UNKNOWN,
        )

        class MockAudioBackend:
            def __init__(self, eps, default_id):
                self.eps = list(eps)
                self.default_id = default_id

            def list_active_render_endpoints(self):
                return list(self.eps)

            def get_default_render_endpoint_id(self, role: int = 0):
                return self.default_id

            def set_default_endpoint(self, device_id: str, roles):
                self.default_id = device_id

        backend = MockAudioBackend([ep_hs, ep_spk], default_id="{id-hs}")
        coord = sofle_sync.BridgeCoordinator(verbose=False)
        d1 = FakeDev("dev1")
        d2 = FakeDev("dev2")
        coord.register_device("dev1", d1)

        with tempfile.TemporaryDirectory() as tmp:
            cfg_file = os.path.join(tmp, "audio_config.json")
            disp = sofle_sync.AudioSwapDispatcher(
                config_path=cfg_file,
                backend=backend,
                on_state_change=coord.set_host_audio_state,
            )
            self.assertEqual(disp.detect_current_state(), sofle_sync.HOST_AUDIO_HEADSET)

            # Swapping immediately pushes MSG_HOST_STATUS (HOST_AUDIO_SPEAKER) to connected device
            d1.written.clear()
            self.assertTrue(disp.swap_audio_output(side="left"))
            self.assertEqual(coord.host_audio_state, sofle_sync.HOST_AUDIO_SPEAKER)
            self.assertEqual(d1.written, [sofle_sync.build_host_status_packet(sofle_sync.HOST_AUDIO_SPEAKER)])

            # Redundant same-state update does not re-send unless force=True
            d1.written.clear()
            coord.set_host_audio_state(sofle_sync.HOST_AUDIO_SPEAKER)
            self.assertEqual(d1.written, [])

            # Connecting a second device immediately pushes cached non-unknown host_audio_state
            coord.register_device("dev2", d2)
            self.assertEqual(len(d2.written), 2)
            self.assertEqual(d2.written[1], sofle_sync.build_host_status_packet(sofle_sync.HOST_AUDIO_SPEAKER))

    def test_win32_write_timeout_cancels_and_waits_for_overlapped_result(self):
        events = []

        def extract_ptr(arg):
            return arg._obj if hasattr(arg, "_obj") else arg

        last_err = 0

        def make_apis(timeout_completes: bool):
            nonlocal last_err
            events.clear()

            def write_file(h, buf, length, written_ptr, ov_ptr):
                nonlocal last_err
                events.append(("write", h))
                last_err = sofle_sync.ERROR_IO_PENDING
                return 0

            def wait_single(ev, ms):
                events.append(("wait", ev, ms))
                return sofle_sync.WAIT_TIMEOUT

            def cancel_io_ex(h, ov_ptr):
                events.append(("cancel_ex", h, ov_ptr is not None))
                return 1

            def get_overlapped(h, ov_ptr, xfer_ptr, bwait):
                events.append(("get_ov", h, bwait))
                if timeout_completes:
                    extract_ptr(xfer_ptr).value = 33
                    return 1
                extract_ptr(xfer_ptr).value = 0
                return 0

            return sofle_sync.Win32HidApis(
                HidD_GetHidGuid=lambda g: None,
                HidD_GetAttributes=lambda h, a: 1,
                HidD_GetPreparsedData=lambda h, p: 1,
                HidD_FreePreparsedData=lambda p: 1,
                HidD_SetNumInputBuffers=lambda h, n: 1,
                HidP_GetCaps=lambda p, c: 0,
                SetupDiGetClassDevsW=lambda *a: 1,
                SetupDiEnumDeviceInterfaces=lambda *a: 0,
                SetupDiGetDeviceInterfaceDetailW=lambda *a: 0,
                SetupDiDestroyDeviceInfoList=lambda *a: 1,
                CreateFileW=lambda *a: 4001,
                ReadFile=lambda *a: 1,
                WriteFile=write_file,
                CloseHandle=lambda h: 1,
                CreateEventW=lambda sec, mr, init, name: 5001 if not events else 5002,
                ResetEvent=lambda ev: 1,
                WaitForSingleObject=wait_single,
                GetOverlappedResult=get_overlapped,
                CancelIoEx=cancel_io_ex,
                get_last_error=lambda: last_err,
            )

        ev_counter = 5000

        def next_ev(*a):
            nonlocal ev_counter
            ev_counter += 1
            return ev_counter

        apis_fail = make_apis(timeout_completes=False)
        apis_fail.CreateEventW = next_ev
        dev_fail = sofle_sync.Win32HidDevice(apis_fail, "\\\\?\\hid#timeout", 33, 33)
        ping = sofle_sync.build_ping_packet(False, True, False)
        with self.assertRaises(OSError):
            dev_fail.write_report(ping)
        cancel_idx = [i for i, e in enumerate(events) if e[0] == "cancel_ex"][0]
        ov_idx = [i for i, e in enumerate(events) if e[0] == "get_ov"][0]
        self.assertLess(cancel_idx, ov_idx)
        self.assertEqual(events[cancel_idx], ("cancel_ex", 4001, True))
        self.assertEqual(events[ov_idx], ("get_ov", 4001, 1))
        dev_fail.close()

        apis_ok = make_apis(timeout_completes=True)
        apis_ok.CreateEventW = next_ev
        dev_ok = sofle_sync.Win32HidDevice(apis_ok, "\\\\?\\hid#raceok", 33, 33)
        dev_ok.write_report(ping)  # Completed right as CancelIoEx ran -> no exception
        cancel_idx2 = [i for i, e in enumerate(events) if e[0] == "cancel_ex"][0]
        ov_idx2 = [i for i, e in enumerate(events) if e[0] == "get_ov"][0]
        self.assertLess(cancel_idx2, ov_idx2)
        self.assertEqual(events[ov_idx2], ("get_ov", 4001, 1))
        dev_ok.close()

    def test_win32_close_waits_for_active_read_loop_before_closing_handles(self):
        trace = []
        in_wait = threading.Event()
        cancel_called = threading.Event()
        last_err = 0

        def extract_ptr(arg):
            return arg._obj if hasattr(arg, "_obj") else arg

        ev_ids = iter([6101, 6102])

        def read_file(h, buf, length, read_ptr, ov_ptr):
            nonlocal last_err
            trace.append(("read_file", h))
            last_err = sofle_sync.ERROR_IO_PENDING
            return 0

        def wait_single(ev, ms):
            in_wait.set()
            cancel_called.wait(timeout=2.0)
            return sofle_sync.WAIT_TIMEOUT

        def cancel_io_ex(h, ov_ptr):
            if ov_ptr is None:
                trace.append(("cancel_all", h))
                cancel_called.set()
            else:
                trace.append(("cancel_ov", h))
            return 1

        def get_ov(h, ov_ptr, xfer_ptr, bwait):
            extract_ptr(xfer_ptr).value = 0
            trace.append(("get_ov", h, bwait))
            return 0

        def close_handle(h):
            trace.append(("close", h))
            return 1

        apis = sofle_sync.Win32HidApis(
            HidD_GetHidGuid=lambda g: None,
            HidD_GetAttributes=lambda h, a: 1,
            HidD_GetPreparsedData=lambda h, p: 1,
            HidD_FreePreparsedData=lambda p: 1,
            HidD_SetNumInputBuffers=lambda h, n: 1,
            HidP_GetCaps=lambda p, c: 0,
            SetupDiGetClassDevsW=lambda *a: 1,
            SetupDiEnumDeviceInterfaces=lambda *a: 0,
            SetupDiGetDeviceInterfaceDetailW=lambda *a: 0,
            SetupDiDestroyDeviceInfoList=lambda *a: 1,
            CreateFileW=lambda *a: 6001,
            ReadFile=read_file,
            WriteFile=lambda *a: 1,
            CloseHandle=close_handle,
            CreateEventW=lambda *a: next(ev_ids),
            ResetEvent=lambda ev: 1,
            WaitForSingleObject=wait_single,
            GetOverlappedResult=get_ov,
            CancelIoEx=cancel_io_ex,
            get_last_error=lambda: last_err,
        )

        dev = sofle_sync.Win32HidDevice(apis, "\\\\?\\hid#concurrent", 33, 33)
        stop_ev = threading.Event()
        worker = threading.Thread(target=dev.read_loop, args=(stop_ev, lambda k, b: None), daemon=True)
        worker.start()

        self.assertTrue(in_wait.wait(timeout=2.0))
        # Concurrently close while read_loop is active
        dev.close()
        worker.join(timeout=2.0)
        self.assertFalse(worker.is_alive())
        # Idempotent second close must not re-close handles
        dev.close()

        close_events = [idx for idx, ev in enumerate(trace) if ev[0] == "close"]
        cancel_ov_idx = [idx for idx, ev in enumerate(trace) if ev[0] == "cancel_ov"][0]
        get_ov_idx = [idx for idx, ev in enumerate(trace) if ev[0] == "get_ov"][0]
        self.assertEqual(trace[get_ov_idx], ("get_ov", 6001, 1))
        self.assertTrue(all(ci > get_ov_idx and ci > cancel_ov_idx for ci in close_events))
        closed_ids = sorted(ev[1] for ev in trace if ev[0] == "close")
        self.assertEqual(closed_ids, [6001, 6101, 6102])

    def test_coordinator_failed_probe_idempotent_unregister_and_peer_fail_during_pair(self):
        class FailingProbeDev(FakeDev):
            def write_report(self, payload: bytes) -> None:
                raise OSError("timeout")

        out_buf = io.StringIO()
        coord = sofle_sync.BridgeCoordinator(verbose=True)
        bad_dev = FailingProbeDev("bad")
        with mock.patch.object(sys, "stdout", out_buf):
            ok = coord.register_device("bad", bad_dev)
            coord.unregister_device("bad")
        self.assertFalse(ok)
        self.assertTrue(bad_dev.closed)
        self.assertNotIn("bad", coord.devices)
        self.assertEqual(out_buf.getvalue().count("Disconnected bad"), 1)

        # Fail peer forward right when newly_paired triggers: must not raise AssertionError
        coord2 = sofle_sync.BridgeCoordinator(verbose=False)
        d_left = FakeDev("devL")
        d_right = FakeDev("devR")
        self.assertTrue(coord2.register_device("devL", d_left))
        coord2.handle_packet("devL", make_half_state(is_left=True))
        self.assertEqual(coord2.roles["left"], "devL")

        def fail_forward(payload: bytes) -> None:
            raise OSError("left hung")

        d_left.write_report = fail_forward  # type: ignore[method-assign]
        self.assertTrue(coord2.register_device("devR", d_right))
        coord2.handle_packet("devR", make_half_state(is_left=False))
        self.assertFalse(coord2.paired)
        self.assertIsNone(coord2.roles["left"])
        self.assertEqual(coord2.roles["right"], "devR")
        self.assertTrue(d_left.closed)
        self.assertIn("devR", coord2.devices)

    def test_windows_core_audio_uses_mta(self):
        backend = sofle_sync.WindowsCoreAudioBackend()
        calls = []

        class MockOle32:
            def CoInitializeEx(self, reserved, coinit):
                calls.append(("init", reserved, coinit))
                return sofle_sync.COM_S_OK

            def CoUninitialize(self):
                calls.append(("uninit",))

        with mock.patch.object(backend, "_load_ole32", return_value=MockOle32()):
            res = backend._with_com(lambda o: "ok")
        self.assertEqual(res, "ok")
        self.assertEqual(calls, [("init", None, sofle_sync.COINIT_MULTITHREADED), ("uninit",)])

        calls.clear()

        class MockOle32Changed:
            def CoInitializeEx(self, reserved, coinit):
                calls.append(("init", reserved, coinit))
                return sofle_sync.COM_RPC_E_CHANGED_MODE

            def CoUninitialize(self):
                calls.append(("uninit",))

        with mock.patch.object(backend, "_load_ole32", return_value=MockOle32Changed()):
            res2 = backend._with_com(lambda o: "sta-ok")
        self.assertEqual(res2, "sta-ok")
        self.assertEqual(calls, [("init", None, sofle_sync.COINIT_MULTITHREADED)])

    def test_file_logger_under_headless_stdout_none(self):
        import pathlib
        import tempfile

        with tempfile.TemporaryDirectory() as tmpdir:
            log_path = pathlib.Path(tmpdir) / "sofle_sync.log"
            logger = sofle_sync._configure_file_logger(str(log_path))
            self.assertIsNotNone(logger)
            coord = sofle_sync.BridgeCoordinator(verbose=False, logger=logger)
            dev_l = FakeDev("devL")
            with mock.patch.object(sys, "stdout", None):
                self.assertTrue(coord.register_device("devL", dev_l))
                coord.close_all()
            self.assertTrue(dev_l.closed)
            self.assertEqual(coord.devices, {})
            for h in list(logger.handlers):
                h.flush()
                h.close()
                logger.removeHandler(h)
            log_text = log_path.read_text(encoding="utf-8")
            self.assertIn("[sofle-sync] Connected devL", log_text)
            self.assertIn("[sofle-sync] Disconnected devL", log_text)

    def test_backend_recovery_retries_and_closes_devices(self):
        import pathlib
        import tempfile

        with tempfile.TemporaryDirectory() as tmpdir:
            log_path = pathlib.Path(tmpdir) / "recovery.log"
            logger = sofle_sync._configure_file_logger(str(log_path))
            coord = sofle_sync.BridgeCoordinator(verbose=False, logger=logger)
            dev = FakeDev("dev1")
            coord.register_device("dev1", dev)
            sleeps = []
            attempts = []

            def flaky_backend(c):
                attempts.append(len(c.devices))
                if len(attempts) < 3:
                    raise OSError(f"transient boom #{len(attempts)}")

            sofle_sync.run_backend_with_recovery(
                flaky_backend,
                coord,
                max_attempts=5,
                sleep_fn=sleeps.append,
            )
            self.assertEqual(attempts, [1, 0, 0])
            self.assertTrue(dev.closed)
            self.assertEqual(sleeps, [2.0, 4.0])
            for h in list(logger.handlers):
                h.flush()
                h.close()
                logger.removeHandler(h)
            log_text = log_path.read_text(encoding="utf-8")
            self.assertIn("transient boom #1", log_text)
            self.assertIn("restarting in 2.0s", log_text)
            self.assertIn("restarting in 4.0s", log_text)

    def test_backend_recovery_propagates_keyboard_interrupt(self):
        coord = sofle_sync.BridgeCoordinator(verbose=False)

        def interrupted_backend(_coord):
            raise KeyboardInterrupt()

        with self.assertRaises(KeyboardInterrupt):
            sofle_sync.run_backend_with_recovery(interrupted_backend, coord)


if __name__ == "__main__":
    unittest.main(verbosity=2)
