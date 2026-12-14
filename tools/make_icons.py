"""Draws the XMB icon for the PS3 package from Moonlight's logo.

  assets/moonlight.svg         Moonlight's logo, from moonlight-qt (app/res/moonlight.svg,
                               https://github.com/moonlight-stream/moonlight-qt, GPLv3)
  assets/ICON0.PNG             320x176 icon in the Game column, logo centred on transparency

The SVG is two circles and one even-odd path, so it is rendered here with PIL directly.
Run: python tools/make_icons.py
"""
import os
import re
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SVG = os.path.join(ROOT, "assets", "moonlight.svg")
OUT = os.path.join(ROOT, "assets", "ICON0.PNG")
SCALE = 8  # supersampling for smooth edges


def rgb(s):
    return tuple(int(v) for v in re.match(r"rgb\((\d+),(\d+),(\d+)\)", s.replace(" ", "")).groups())


def render_logo(svg_text, size):
    """Renders the logo (viewBox 0 0 256 256) to a size x size RGBA image."""
    big = size * SCALE
    k = big / 256.0
    img = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for cx, cy, r, fill in re.findall(
            r'<circle[^>]*cx="([\d.]+)"[^>]*cy="([\d.]+)"[^>]*r="([\d.]+)"[^>]*fill="([^"]+)"', svg_text):
        cx, cy, r = float(cx) * k, float(cy) * k, float(r) * k
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=rgb(fill) + (255,))
    for path, fill in re.findall(r'<path d="([^"]+)"[^>]*fill="([^"]+)"', svg_text):
        nums = [float(n) for n in re.findall(r"-?[\d.]+", path)]
        pts = [(nums[i] * k, nums[i + 1] * k) for i in range(0, len(nums) - 1, 2)]
        d.polygon(pts, fill=rgb(fill) + (255,))  # a single outline: even-odd is the same here
    return img.resize((size, size), Image.LANCZOS)


def main():
    svg_text = open(SVG, encoding="utf-8").read()
    icon = Image.new("RGBA", (320, 176), (0, 0, 0, 0))
    logo = render_logo(svg_text, 160)
    icon.alpha_composite(logo, ((320 - 160) // 2, (176 - 160) // 2))
    icon.save(OUT, optimize=True)
    print("wrote", OUT)


if __name__ == "__main__":
    sys.exit(main())
