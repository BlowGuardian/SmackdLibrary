# thememanager/gen_assets.py
# Python 3 + Pillow / Verifies real-derived Xbox 360 & NiNJA PNG assets in assets/x360/
import os
import sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT_DIR = os.path.join(ROOT, "assets", "x360")

REQUIRED_ASSETS = {
    "x360_orb.png": "RGBA",
    "orb_ninja.png": "RGBA",
    "x360_trophy.png": "RGBA",
    "crest_ninja.png": "RGBA",
    "bg_nxe.png": "RGB",
    "bg_blades.png": "RGB",
    "bg_ninja.png": "RGB",
}


def verify_assets():
    ok = True
    for name, expected_mode in REQUIRED_ASSETS.items():
        path = os.path.join(OUT_DIR, name)
        if not os.path.isfile(path) or os.path.getsize(path) == 0:
            print(f"MISSING: {path}", file=sys.stderr)
            ok = False
            continue
        im = Image.open(path)
        im.verify()
        im2 = Image.open(path)
        if im2.mode != expected_mode:
            print(f"BAD MODE {name}: {im2.mode} != {expected_mode}", file=sys.stderr)
            ok = False
        else:
            print(f"OK {name}: {im2.size} {im2.mode} ({os.path.getsize(path)} B)")
    return ok


if __name__ == "__main__":
    sys.exit(0 if verify_assets() else 1)
