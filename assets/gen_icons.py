"""Generate the Home Assistant brand assets for OBS WebRemote.

Run inside a container with cairosvg + Pillow + libcairo2 + fonts-dejavu-core:
    python assets/gen_icons.py

Outputs into custom_components/obs_web_remote/brand/ (Brands Proxy API, HA>=2026.3;
the same files also go to a home-assistant/brands PR under custom_integrations/):
- icon.png (256x256) + icon@2x.png (512x512)   -- square, full-bleed
- logo.png + logo@2x.png                        -- landscape, alpha-trimmed

The logo width is computed from the real font metrics so the wordmark is never
clipped; assets/logo.svg is (re)generated here.
"""
import io
import os

import cairosvg
from PIL import Image, ImageFont

DEST = "custom_components/obs_web_remote/brand"
FONT_DIR = "/usr/share/fonts/truetype/dejavu"

SIZE = 58
LETTER_SPACING = 0.5
TEXT_X = 168
RIGHT_PAD = 48
HEIGHT = 160

os.makedirs(DEST, exist_ok=True)


def _width(font_file: str, text: str) -> float:
    font = ImageFont.truetype(f"{FONT_DIR}/{font_file}", SIZE)
    return font.getlength(text) + LETTER_SPACING * len(text)


# --- regenerate assets/logo.svg with a viewBox wide enough for the wordmark ---
text_w = _width("DejaVuSans-Bold.ttf", "OBS") + _width("DejaVuSans.ttf", " WebRemote")
vb_w = int(TEXT_X + text_w + RIGHT_PAD)

logo_svg = f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {vb_w} {HEIGHT}" role="img" aria-label="OBS WebRemote">
  <g transform="translate(16,16) scale(0.5)">
    <rect width="256" height="256" rx="56" fill="#1d2026"/>
    <circle cx="128" cy="128" r="20" fill="#3a8dff"/>
    <g fill="none" stroke="#3a8dff" stroke-width="16" stroke-linecap="round">
      <path d="M88 168 a56 56 0 0 1 0 -80"/>
      <path d="M168 88 a56 56 0 0 1 0 80"/>
    </g>
  </g>
  <text x="{TEXT_X}" y="100" font-family="DejaVu Sans, sans-serif" font-size="{SIZE}" letter-spacing="{LETTER_SPACING}" fill="#3a8dff" font-weight="800">OBS<tspan font-weight="400"> WebRemote</tspan></text>
</svg>
"""
with open("assets/logo.svg", "w", encoding="utf-8") as fh:
    fh.write(logo_svg)
print(f"wrote assets/logo.svg (viewBox {vb_w}x{HEIGHT})")


# --- icons: square, full-bleed (already trimmed) ---
cairosvg.svg2png(url="assets/icon.svg", write_to=f"{DEST}/icon.png",
                 output_width=256, output_height=256)
cairosvg.svg2png(url="assets/icon.svg", write_to=f"{DEST}/icon@2x.png",
                 output_width=512, output_height=512)
print("wrote icon.png (256) + icon@2x.png (512)")


# --- logo: render then alpha-trim transparent margins ---
def trimmed_logo(scale: int, out: str) -> tuple[int, int]:
    data = cairosvg.svg2png(url="assets/logo.svg", scale=scale)
    img = Image.open(io.BytesIO(data)).convert("RGBA")
    bbox = img.getbbox()
    if bbox:
        img = img.crop(bbox)
    img.save(out, optimize=True)
    return img.size


print("logo.png", trimmed_logo(1, f"{DEST}/logo.png"))
print("logo@2x.png", trimmed_logo(2, f"{DEST}/logo@2x.png"))
