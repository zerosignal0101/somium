#!/usr/bin/env python3
"""Generate the Windows icon assets from the vector master.

The app icon follows the same pixel-aligned geometry as renderAppLod() in
src/ui/icons.cpp so the resource icon and the runtime icon stay identical.
File-type icons reuse the same tile and waveform motif and only swap the
accent colour and the extension label.

Run from the repository root:  python tools/make_icons.py
"""

from __future__ import annotations

import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"

BASE = (0x14, 0x18, 0x1F, 255)
STROKE = (0x26, 0x2E, 0x3B, 255)
NEUTRAL = (0xE6, 0xEA, 0xF0, 255)
TEAL = (0x2C, 0xC9, 0xA8, 255)

LOSSLESS = (0x4D, 0xA3, 0xFF, 255)
LOSSY = (0xEB, 0x90, 0x34, 255)
MIDI = (0x42, 0xB8, 0x83, 255)
SPECIAL = (0x6E, 0x7B, 0xF2, 255)
VIDEO = (0x9A, 0x6C, 0xF0, 255)

FONT_PATHS = [
    Path("C:/Windows/Fonts/segoeuib.ttf"),
    Path("C:/Windows/Fonts/arialbd.ttf"),
    Path("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"),
]

APP_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
FILE_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]


def rect(draw: ImageDraw.ImageDraw, x: float, y: float, w: float, h: float, color) -> None:
    draw.rectangle([round(x), round(y), round(x + w) - 1, round(y + h) - 1], fill=color)


def app_icon(size: int) -> Image.Image:
    if size <= 24:
        # Small LOD: integer-aligned bars, no anti-aliasing (renderAppLod()).
        image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)
        pad = 1 if size >= 20 else 0
        box = size - 2 * pad
        draw.rectangle([pad, pad, pad + box - 1, pad + box - 1], fill=BASE, outline=STROKE)
        bar_w = 3 if size >= 22 else 2
        gap = 3 if size >= 22 else 2
        start = (size - (3 * bar_w + 2 * gap)) // 2
        center_h = box - 4
        side_h = max(4, box // 2)
        rect(draw, start, pad + 3, bar_w, side_h, NEUTRAL)
        rect(draw, start + bar_w + gap, pad + 2, bar_w, center_h, TEAL)
        rect(draw, start + 2 * (bar_w + gap), pad + box - 3 - side_h, bar_w, side_h, NEUTRAL)
        return image

    ss = 4
    canvas = size * ss
    image = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    if size <= 48:
        margin = canvas * 80 / 1024
        side = canvas - 2 * margin
        radius = side * 184 / 864
        draw.rounded_rectangle(
            [margin, margin, margin + side, margin + side],
            radius=radius,
            fill=BASE,
            outline=STROKE,
            width=max(1, round(canvas * 16 / 1024)),
        )
        bar_w = (4 if size >= 48 else 2) * ss
        gap = (3 if size >= 48 else 2) * ss
        total = 5 * bar_w + 4 * gap
        x0 = (canvas - total) // 2
        bars = [
            (0.375, 0.22, NEUTRAL),
            (0.265, 0.36, NEUTRAL),
            (0.220, 0.56, TEAL),
            (0.375, 0.36, NEUTRAL),
            (0.405, 0.22, NEUTRAL),
        ]
        for index, (top, height, color) in enumerate(bars):
            rect(draw, x0 + index * (bar_w + gap), round(top * size) * ss,
                 bar_w, max(3, round(height * size)) * ss, color)
        return image.resize((size, size), Image.LANCZOS)

    scale = canvas / 1024.0
    draw.rounded_rectangle(
        [80 * scale, 80 * scale, 944 * scale, 944 * scale],
        radius=184 * scale,
        fill=BASE,
        outline=STROKE,
        width=max(1, round(16 * scale)),
    )
    for x, y, w, h in [(262, 384, 68, 224), (382, 272, 68, 368),
                       (574, 384, 68, 368), (694, 416, 68, 224)]:
        draw.rounded_rectangle([x * scale, y * scale, (x + w) * scale, (y + h) * scale],
                               radius=10 * scale, fill=NEUTRAL)
    draw.polygon([(486 * scale, 184 * scale), (538 * scale, 184 * scale),
                  (512 * scale, 216 * scale)], fill=TEAL)
    draw.rounded_rectangle([478 * scale, 236 * scale, 546 * scale, 788 * scale],
                           radius=10 * scale, fill=TEAL)
    return image.resize((size, size), Image.LANCZOS)


def font_path() -> Path:
    for path in FONT_PATHS:
        if path.exists():
            return path
    raise SystemExit("No bold sans font found; add one to FONT_PATHS.")


def fit_font(label: str, max_width: float, max_height: float) -> ImageFont.FreeTypeFont:
    path = font_path()
    size = max(4, round(max_height))
    while size > 4:
        font = ImageFont.truetype(str(path), size)
        left, top, right, bottom = font.getbbox(label)
        if right - left <= max_width and bottom - top <= max_height:
            return font
        size -= 1
    return ImageFont.truetype(str(font_path()), 4)


def rounded_tile(draw: ImageDraw.ImageDraw, canvas: int, radius: float, stroke: float) -> None:
    margin = canvas * 80 / 1024
    side = canvas - 2 * margin
    draw.rounded_rectangle(
        [margin, margin, margin + side, margin + side],
        radius=radius, fill=BASE, outline=STROKE, width=max(1, round(stroke)),
    )


def file_icon(size: int, label: str, accent) -> Image.Image:
    """A Somium tile carrying the format's accent colour and label."""
    if size < 32:
        # Text is illegible at these sizes; three integer-aligned bars and the
        # accented centre stay crisp and still separate the format families.
        image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)
        pad = 1 if size >= 20 else 0
        box = size - 2 * pad
        # Below 32 px the label stops fitting, so the tile itself carries the
        # format family in its accent colour and keeps the waveform dark.
        draw.rectangle([pad, pad, pad + box - 1, pad + box - 1], fill=accent)
        bar_w = 3 if size >= 22 else 2
        gap = 3 if size >= 22 else 2
        start = (size - (3 * bar_w + 2 * gap)) // 2
        center_h = box - 4
        side_h = max(4, box // 2)
        rect(draw, start, pad + 3, bar_w, side_h, BASE)
        rect(draw, start + bar_w + gap, pad + 2, bar_w, center_h, BASE)
        rect(draw, start + 2 * (bar_w + gap), pad + box - 3 - side_h, bar_w, side_h, BASE)
        return image

    ss = 4
    canvas = size * ss
    image = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    rounded_tile(draw, canvas, radius=canvas * 46 / 256, stroke=canvas * 4 / 256)

    if size < 64:
        # Medium sizes: the label alone, large and centred, with a short
        # accent rule underneath as the family marker.
        max_width = canvas * 0.72
        font = fit_font(label, max_width, canvas * 0.38)
        draw.text((canvas / 2, canvas * 0.46), label, font=font, fill=accent, anchor="mm")
        rule_w = min(max_width, canvas * 0.34)
        rect(draw, (canvas - rule_w) / 2, canvas * 0.70, rule_w, canvas * 0.05, accent)
        return image.resize((size, size), Image.LANCZOS)

    # Large sizes: the app's waveform plus a filled label capsule.
    bar_w = canvas * 14 / 256
    gap = canvas * 9 / 256
    x0 = (canvas - (5 * bar_w + 4 * gap)) / 2
    heights = [44, 72, 100, 72, 44]
    center_y = canvas * 104 / 256
    for index, height in enumerate(heights):
        h = canvas * height / 256
        color = accent if index == 2 else NEUTRAL
        rect(draw, x0 + index * (bar_w + gap), center_y - h / 2, bar_w, h, color)

    font = fit_font(label, canvas * 0.52, canvas * 0.16)
    left, top, right, bottom = font.getbbox(label)
    text_w = right - left
    text_h = bottom - top
    capsule_h = canvas * 48 / 256
    capsule_w = max(canvas * 0.42, text_w + canvas * 0.16)
    capsule_x = (canvas - capsule_w) / 2
    capsule_y = canvas * 164 / 256
    draw.rounded_rectangle([capsule_x, capsule_y, capsule_x + capsule_w, capsule_y + capsule_h],
                           radius=capsule_h / 2, fill=accent)
    draw.text((canvas / 2, capsule_y + capsule_h / 2), label, font=font, fill=BASE, anchor="mm")
    return image.resize((size, size), Image.LANCZOS)


def write_ico(path: Path, frames: list[Image.Image]) -> None:
    """Write a multi-resolution ICO; small frames use BMP, large ones PNG."""
    payloads: list[bytes] = []
    for image in frames:
        if image.width >= 128:
            buffer = io.BytesIO()
            image.save(buffer, format="PNG", optimize=True)
            payloads.append(buffer.getvalue())
            continue

        width, height = image.size
        rows = image.tobytes("raw", "BGRA")
        stride = width * 4
        flipped = b"".join(rows[y * stride:(y + 1) * stride] for y in reversed(range(height)))
        header = struct.pack("<IiiHHIIiiII", 40, width, height * 2, 1, 32, 0, width * height * 4,
                             0, 0, 0, 0)
        mask_stride = ((width + 31) // 32) * 4
        mask = b"\x00" * (mask_stride * height)
        payloads.append(header + flipped + mask)

    offset = 6 + 16 * len(frames)
    directory = b""
    for image, payload in zip(frames, payloads):
        width, height = image.size
        directory += struct.pack("<BBBBHHII", 0 if width >= 256 else width,
                                 0 if height >= 256 else height, 0, 0, 1, 32,
                                 len(payload), offset)
        offset += len(payload)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(struct.pack("<HHH", 0, 1, len(frames)) + directory + b"".join(payloads))


def main() -> None:
    write_ico(ASSETS / "somium.ico", [app_icon(size) for size in APP_SIZES])

    types = {
        "mp3": ("MP3", LOSSY),
        "aac": ("AAC", LOSSY),
        "m4a": ("M4A", LOSSY),
        "ogg": ("OGG", LOSSY),
        "opus": ("OPUS", LOSSY),
        "wma": ("WMA", LOSSY),
        "flac": ("FLAC", LOSSLESS),
        "wav": ("WAV", LOSSLESS),
        "ape": ("APE", LOSSLESS),
        "aiff": ("AIFF", LOSSLESS),
        "midi": ("MIDI", MIDI),
        "dsd": ("DSD", SPECIAL),
        "module": ("MOD", MIDI),
        "video": ("MP4", VIDEO),
        "audio": ("AUD", TEAL),
    }
    for name, (label, accent) in types.items():
        write_ico(ASSETS / "fileicons" / f"{name}.ico",
                  [file_icon(size, label, accent) for size in FILE_SIZES])

    # Contact sheet for eyeballing the artwork at the sizes Explorer uses.
    rows = [
        [app_icon(16), app_icon(32), app_icon(48), app_icon(64)],
        [file_icon(16, l, a) for l, a in types.values()],
        [file_icon(32, l, a) for l, a in types.values()],
        [file_icon(64, l, a) for l, a in types.values()],
    ]
    columns = max(len(row) for row in rows)
    preview = Image.new("RGBA", (columns * 72, len(rows) * 72), (0xEE, 0xF1, 0xF5, 255))
    for y, row in enumerate(rows):
        for x, image in enumerate(row):
            preview.alpha_composite(image, (4 + x * 72, 4 + y * 72))
    preview.save(ROOT / "build" / "icon-preview.png")


if __name__ == "__main__":
    main()
