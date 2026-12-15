#!/usr/bin/env python3
import sys
import struct
import zlib
from pathlib import Path

W, H = 64, 128

def save_png(filename, pixels, scale=3):
    h = len(pixels)
    w = len(pixels[0])
    sh, sw = h * scale, w * scale
    raw = bytearray()
    for y in range(sh):
        raw.append(0)
        sy = y // scale
        for x in range(sw):
            sx = x // scale
            raw.extend(pixels[sy][sx])

    def chunk(ctype, data):
        c = ctype + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", sw, sh, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(filename, "wb") as f:
        f.write(png)

def load_fb(path):
    with open(path, "rb") as f:
        data = f.read()
    assert len(data) == 1024
    return data

def fb_get_px(fb, x, y):
    idx = (y >> 3) * W + x
    return (fb[idx] & (1 << (y & 7))) != 0

base = Path(sys.argv[1]) if len(sys.argv) > 1 else (Path(__file__).resolve().parent / "out")
trrs_states = [
    "l0_qwerty",
    "l0_shift",
    "l1_lower",
    "l2_raise",
    "l3_adjust",
]

# Row 1: TRRS pairs; Row 2: Left-side Dual-USB mode states (DISC, WAIT, SYNC 3:ADJS)
panels = []
for key in trrs_states:
    panels.append((load_fb(f"{base}/fb_{key}_left.bin"), load_fb(f"{base}/fb_{key}_right.bin")))

single_usb = [
    load_fb(f"{base}/fb_usb_disc_left.bin"),
    load_fb(f"{base}/fb_usb_wait_left.bin"),
    load_fb(f"{base}/fb_usb_sync_left.bin"),
    load_fb(f"{base}/fb_rgb_app_left.bin"),
    load_fb(f"{base}/fb_rgb_app_right.bin"),
    load_fb(f"{base}/fb_rgb_app_adj_right.bin"),
    load_fb(f"{base}/fb_rgb_app_off_left.bin"),
    load_fb(f"{base}/fb_settings_app_left.bin"),
    load_fb(f"{base}/fb_settings_app_right.bin"),
    load_fb(f"{base}/fb_settings_app_reboot_left.bin"),
    load_fb(f"{base}/fb_settings_app_reboot_right.bin"),
]

pad = 6
cols = 5
pair_w = W * 2 + pad
total_w = cols * (pair_w + pad * 2)
total_h = 3 * (H + pad * 2)
canvas = [[(30, 35, 45) for _ in range(total_w)] for _ in range(total_h)]

for i, (fb_l, fb_r) in enumerate(panels):
    ox = i * (pair_w + pad * 2) + pad
    oy = pad
    for y in range(H):
        for x in range(W):
            canvas[oy + y][ox + x] = (210, 245, 255) if fb_get_px(fb_l, x, y) else (10, 14, 20)
            canvas[oy + y][ox + W + pad + x] = (210, 245, 255) if fb_get_px(fb_r, x, y) else (10, 14, 20)

# Row 2: Left Dual-USB modes + RGB Info App pair (normal); Row 3: RGB Info Right/Left + Settings App pairs
for i in range(3):
    fb = single_usb[i]
    ox = i * (pair_w + pad * 2) + pad
    oy = H + pad * 3
    for y in range(H):
        for x in range(W):
            canvas[oy + y][ox + x] = (210, 245, 255) if fb_get_px(fb, x, y) else (10, 14, 20)

rgb_pairs = [
    (3 * (pair_w + pad * 2) + pad, H + pad * 3, single_usb[3], single_usb[4]),
    (pad, 2 * (H + pad * 2) + pad, single_usb[6], single_usb[5]),
    (1 * (pair_w + pad * 2) + pad, 2 * (H + pad * 2) + pad, single_usb[7], single_usb[8]),
    (2 * (pair_w + pad * 2) + pad, 2 * (H + pad * 2) + pad, single_usb[9], single_usb[10]),
]
for ox, oy, fb_l, fb_r in rgb_pairs:
    for y in range(H):
        for x in range(W):
            canvas[oy + y][ox + x] = (210, 245, 255) if fb_get_px(fb_l, x, y) else (10, 14, 20)
            canvas[oy + y][ox + W + pad + x] = (210, 245, 255) if fb_get_px(fb_r, x, y) else (10, 14, 20)

out = Path(sys.argv[2]) if len(sys.argv) > 2 else (base / "oled_layout_preview.png")
out.parent.mkdir(parents=True, exist_ok=True)
save_png(str(out), canvas, scale=3)
print("Saved", out)
