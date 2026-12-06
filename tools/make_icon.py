#!/usr/bin/env python3
"""Draw the application icon (run from the project root)."""
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "src" / "app.ico"

SCALE = 1024


def lerp(a, b, t):
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(3))


def main():
    image = Image.new("RGBA", (SCALE, SCALE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    # Rounded dark tile with a subtle vertical gradient.
    pad = 32
    radius = 210
    tile = Image.new("RGBA", (SCALE, SCALE), (0, 0, 0, 0))
    grad = Image.new("RGBA", (SCALE, SCALE))
    gd = ImageDraw.Draw(grad)
    top = (25, 32, 44)
    bottom = (10, 14, 20)
    for y in range(SCALE):
        color = lerp(top, bottom, y / SCALE)
        gd.line((0, y, SCALE, y), fill=color + (255,))
    mask = Image.new("L", (SCALE, SCALE), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle((pad, pad, SCALE - pad, SCALE - pad),
                         radius=radius, fill=255)
    tile.paste(grad, (0, 0), mask)
    image.alpha_composite(tile)

    # Border.
    border = Image.new("RGBA", (SCALE, SCALE), (0, 0, 0, 0))
    bd = ImageDraw.Draw(border)
    bd.rounded_rectangle((pad, pad, SCALE - pad, SCALE - pad),
                         radius=radius, outline=(62, 84, 108, 255),
                         width=10)
    image.alpha_composite(border)

    # Soft glow behind the waveform.
    glow = Image.new("RGBA", (SCALE, SCALE), (0, 0, 0, 0))
    gdd = ImageDraw.Draw(glow)
    points = []
    for x in range(150, SCALE - 130, 8):
        t = (x - 150) / (SCALE - 280)
        envelope = 0.35 + 0.65 * math.sin(math.pi * min(1.0, max(0.0, t)))
        y = SCALE / 2 + math.sin(t * math.pi * 7.0) * 190 * envelope
        points.append((x, y))
    gdd.line(points, fill=(60, 160, 235, 120), width=70, joint="curve")
    glow = glow.filter(ImageFilter.GaussianBlur(36))
    image.alpha_composite(glow)

    # Main waveform.
    wave = Image.new("RGBA", (SCALE, SCALE), (0, 0, 0, 0))
    wd = ImageDraw.Draw(wave)
    wd.line(points, fill=(112, 202, 255, 255), width=44, joint="curve")
    image.alpha_composite(wave)

    # Three small "channels" in the lower-left corner.
    accent = ImageDraw.Draw(image)
    for i, h in enumerate((54, 94, 70)):
        x = 150 + i * 44
        accent.rounded_rectangle((x, 760 - h, x + 26, 760),
                                 radius=10, fill=(86, 184, 255, 255))

    sizes = [(16, 16), (20, 20), (24, 24), (32, 32),
             (48, 48), (64, 64), (128, 128), (256, 256)]
    image.save(OUT, format="ICO", sizes=sizes)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
