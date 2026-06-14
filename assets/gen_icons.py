"""Rasterize the project artwork into PNGs for the HA integration (HACS/brands).

Run inside a container with cairosvg + Pillow + libcairo2 + fonts-dejavu-core:
    python assets/gen_icons.py

- icon.png : square mark, 256x256 (brands "icon")
- logo.png : horizontal mark + wordmark (brands "logo"), transparent bg

The logo width is computed from the real font metrics so the wordmark never gets
clipped; `assets/logo.svg` is (re)generated here from `assets/icon.svg`'s mark.
"""
import cairosvg
from PIL import ImageFont

DEST = "custom_components/obs_web_remote"
FONT_DIR = "/usr/share/fonts/truetype/dejavu"

SIZE = 58            # wordmark font-size (px)
LETTER_SPACING = 0.5  # svg letter-spacing (px per glyph)
TEXT_X = 168          # wordmark left edge (after the badge)
RIGHT_PAD = 48        # breathing room on the right
HEIGHT = 160


def _width(font_file: str, text: str) -> float:
    font = ImageFont.truetype(f"{FONT_DIR}/{font_file}", SIZE)
    return font.getlength(text) + LETTER_SPACING * len(text)


# "OBS" is weight 800 (bold face), " WebRemote" is regular.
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

cairosvg.svg2png(
    url="assets/icon.svg",
    write_to=f"{DEST}/icon.png",
    output_width=256,
    output_height=256,
)
print("wrote", f"{DEST}/icon.png")

cairosvg.svg2png(url="assets/logo.svg", write_to=f"{DEST}/logo.png", output_width=vb_w)
print("wrote", f"{DEST}/logo.png")
