# thememanager/gen_branding.py
# Python 3 + Pillow / Branding generator (icon0.png 512x512 RGB, pic1.png 1920x1080 RGB) / Host build / SmackdThemes
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ASSETS_X360 = os.path.join(ROOT, "assets", "x360")
FONT_PATH = os.path.join(ROOT, "assets", "fonts", "NotoSans-Regular.ttf")


def load_font(sz):
    if os.path.isfile(FONT_PATH):
        return ImageFont.truetype(FONT_PATH, sz)
    return ImageFont.load_default()


def paste_rgba(dst, path, box):
    if not os.path.isfile(path):
        return False
    im = Image.open(path).convert("RGBA").resize((box[2], box[3]), Image.Resampling.LANCZOS)
    dst.alpha_composite(im, (box[0], box[1]))
    return True


def make_icon0():
    base = Image.new("RGBA", (512, 512), (9, 12, 18, 255))
    bg_path = os.path.join(ASSETS_X360, "bg_ninja.png")
    if os.path.isfile(bg_path):
        bg = Image.open(bg_path).convert("RGBA").resize((512, 512), Image.Resampling.LANCZOS)
        base.alpha_composite(bg)
        shade = Image.new("RGBA", (512, 512), (8, 10, 16, 135))
        base.alpha_composite(shade)

    d = ImageDraw.Draw(base, "RGBA")
    d.rectangle([12, 12, 500, 500], outline=(40, 184, 40, 255), width=4)
    d.rectangle([12, 12, 500, 20], fill=(157, 78, 221, 255))

    # Real Xbox 360 Chrome Sphere + NiNJA Shuriken Crest
    paste_rgba(base, os.path.join(ASSETS_X360, "x360_orb.png"), (44, 34, 184, 184))
    paste_rgba(base, os.path.join(ASSETS_X360, "crest_ninja.png"), (284, 34, 184, 184))

    # High-contrast Xbox 360 Achievement Toast Bar Preview
    d.rounded_rectangle([32, 246, 480, 342], radius=48, fill=(14, 18, 24, 248), outline=(40, 184, 40, 255), width=4)
    paste_rgba(base, os.path.join(ASSETS_X360, "x360_trophy.png"), (46, 258, 72, 72))
    f_pill = load_font(22)
    f_sub = load_font(17)
    d.text((134, 266), "Achievement Unlocked", font=f_pill, fill=(255, 255, 255, 255))
    d.text((134, 298), "Xbox 360 + NiNJA Stealth", font=f_sub, fill=(134, 239, 172, 255))

    f1 = load_font(40)
    f2 = load_font(20)
    lbl = "SMACKD THEMES"
    b1 = d.textbbox((0, 0), lbl, font=f1)
    d.text((256 - (b1[2] - b1[0]) // 2, 376), lbl, font=f1, fill=(255, 255, 255, 255))
    sub = "XBOX 360 NXE  |  BLADES  |  NiNJA"
    b2 = d.textbbox((0, 0), sub, font=f2)
    d.text((256 - (b2[2] - b2[0]) // 2, 434), sub, font=f2, fill=(0, 240, 255, 255))

    out = os.path.join(HERE, "icon0.png")
    base.convert("RGB").save(out, format="PNG")
    return out


def make_pic1():
    base = Image.new("RGBA", (1920, 1080), (9, 12, 18, 255))
    bg_path = os.path.join(ASSETS_X360, "bg_nxe.png")
    if os.path.isfile(bg_path):
        bg = Image.open(bg_path).convert("RGBA").resize((1920, 1080), Image.Resampling.LANCZOS)
        base.alpha_composite(bg)
        shade = Image.new("RGBA", (1920, 1080), (8, 12, 18, 165))
        base.alpha_composite(shade)

    d = ImageDraw.Draw(base, "RGBA")
    d.rectangle([0, 42, 1920, 48], fill=(40, 184, 40, 255))
    d.rectangle([0, 1032, 1920, 1038], fill=(157, 78, 221, 255))

    paste_rgba(base, os.path.join(ASSETS_X360, "x360_orb.png"), (220, 390, 220, 220))
    paste_rgba(base, os.path.join(ASSETS_X360, "crest_ninja.png"), (1480, 390, 220, 220))

    d.rounded_rectangle([490, 370, 1430, 640], radius=16, fill=(11, 15, 22, 235), outline=(40, 184, 40, 255), width=3)
    f_title = load_font(74)
    f_sub = load_font(30)
    t1 = "#GETSMACKD  XBOX 360"
    b1 = d.textbbox((0, 0), t1, font=f_title)
    d.text((960 - (b1[2] - b1[0]) // 2, 420), t1, font=f_title, fill=(255, 255, 255, 255))

    t2 = "NXE 2008  •  Classic Blades 2005  •  NiNJA Stealth XBLS"
    b2 = d.textbbox((0, 0), t2, font=f_sub)
    d.text((960 - (b2[2] - b2[0]) // 2, 535), t2, font=f_sub, fill=(103, 232, 249, 255))

    out = os.path.join(HERE, "pic1.png")
    base.convert("RGB").save(out, format="PNG")
    return out


if __name__ == "__main__":
    print("Generated:", make_icon0(), make_pic1())
