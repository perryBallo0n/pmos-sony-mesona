#!/usr/bin/env python3
"""Generate a 320x480 RGB565 RLE boot logo (/logo.rle) for Sony Xperia Miro (ST23i).

Usage:
    python3 make_logo_rle.py <input_image> <output_rle> [preview_png]
"""
from collections import deque
import math
import os
import struct
import sys
from PIL import Image, ImageDraw, ImageFont

W, H = 320, 480
BULB_SIZE = 96
TEXT = "XPERIA"
TEXT_COLOR = (255, 216, 74)


def color_dist(c1, c2):
    return math.sqrt((c1[0] - c2[0]) ** 2 + (c1[1] - c2[1]) ** 2 + (c1[2] - c2[2]) ** 2)


def remove_outer_bg(im):
    im = im.convert("RGBA")
    w, h = im.size
    px = im.load()
    bg = px[4, 4][:3]
    visited = [[False] * w for _ in range(h)]
    is_bg = [[False] * w for _ in range(h)]
    q = deque()
    for sx, sy in [(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)]:
        visited[sy][sx] = True
        q.append((sx, sy))

    thresh = 42.0
    while q:
        x, y = q.popleft()
        if color_dist(px[x, y][:3], bg) <= thresh:
            is_bg[y][x] = True
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and 0 <= ny < h and not visited[ny][nx]:
                    visited[ny][nx] = True
                    q.append((nx, ny))

    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    opx = out.load()
    for y in range(h):
        for x in range(w):
            if is_bg[y][x]:
                opx[x, y] = (0, 0, 0, 0)
            else:
                r, g, b, _ = px[x, y]
                d = color_dist((r, g, b), bg)
                near_bg = any(
                    0 <= x + dx < w and 0 <= y + dy < h and is_bg[y + dy][x + dx]
                    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))
                )
                if near_bg and d < 95.0:
                    alpha = int(max(0, min(255, ((d - thresh) / (95.0 - thresh)) * 255)))
                    opx[x, y] = (r, g, b, alpha)
                else:
                    opx[x, y] = (r, g, b, 255)

    bbox = out.getbbox()
    if bbox:
        pad = 2
        out = out.crop((
            max(0, bbox[0] - pad),
            max(0, bbox[1] - pad),
            min(w, bbox[2] + pad),
            min(h, bbox[3] + pad),
        ))
    return out


def load_font(size):
    for path in (
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    ):
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def encode_rle565(im, out_path):
    pixels = list(im.convert("RGB").getdata())
    assert len(pixels) == W * H
    out = bytearray()
    prev = None
    cnt = 0
    for r, g, b in pixels:
        val = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        if prev is None:
            prev, cnt = val, 1
        elif val == prev and cnt < 65535:
            cnt += 1
        else:
            out.extend(struct.pack("<HH", cnt, prev))
            prev, cnt = val, 1
    if cnt > 0:
        out.extend(struct.pack("<HH", cnt, prev))
    with open(out_path, "wb") as f:
        f.write(out)


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip(), file=sys.stderr)
        sys.exit(2)
    src_path, rle_out = sys.argv[1], sys.argv[2]
    preview_out = sys.argv[3] if len(sys.argv) > 3 else None

    emblem = remove_outer_bg(Image.open(src_path))
    emblem.thumbnail((BULB_SIZE, BULB_SIZE), Image.LANCZOS)
    bw, bh = emblem.size

    canvas = Image.new("RGB", (W, H), (0, 0, 0))
    canvas.paste(emblem, ((W - bw) // 2, 152 + (BULB_SIZE - bh) // 2), emblem)

    draw = ImageDraw.Draw(canvas)
    font = load_font(18)
    spacing = 5
    widths = [draw.textbbox((0, 0), ch, font=font)[2] for ch in TEXT]
    tx = (W - (sum(widths) + spacing * (len(TEXT) - 1))) // 2
    for ch, cw in zip(TEXT, widths):
        draw.text((tx, 272), ch, font=font, fill=TEXT_COLOR)
        tx += cw + spacing

    encode_rle565(canvas, rle_out)
    if preview_out:
        canvas.save(preview_out)
    print(f"Wrote {rle_out}")


if __name__ == "__main__":
    main()
