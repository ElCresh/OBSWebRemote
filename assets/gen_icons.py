"""Rasterize assets/icon.svg into PNGs for the HA integration (HACS/brands).

Run inside a container that has cairosvg + libcairo2:
    python assets/gen_icons.py
"""
import cairosvg

SRC = "assets/icon.svg"
TARGETS = {
    "custom_components/obs_web_remote/icon.png": 256,
    "custom_components/obs_web_remote/logo.png": 256,
}

for path, size in TARGETS.items():
    cairosvg.svg2png(url=SRC, write_to=path, output_width=size, output_height=size)
    print("wrote", path)
