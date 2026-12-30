# thememanager/gen_branding.py
# Python 3 + Pillow / Branding generator (icon0.png 512x512 RGB, pic1.png 1920x1080 RGB) / Host build / SmackdThemes
import math
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FONT_PATH = os.path.join(ROOT, "assets", "fonts", "NotoSans-Regular.ttf")


def load_font(sz):
    if os.path.isfile(FONT_PATH):
        return ImageFont.truetype(FONT_PATH, sz)
    return ImageFont.load_default()


def backdrop(w, h, bg=(7, 8, 14), acc1=(157, 78, 221), acc2=(0, 240, 255)):
    img = Image.new("RGB", (w, h), bg)
    px = img.load()
    step = 2 if w >= 1280 else 1
    for y in range(0, h, step):
        ny = y / float(h)
        for x in range(0, w, step):
            nx = x / float(w)
            g1 = math.exp(-((nx - 0.22) ** 2 + (ny - 0.28) ** 2) * 5.2) * 0.28
            g2 = math.exp(-((nx - 0.80) ** 2 + (ny - 0.72) ** 2) * 5.2) * 0.22
            r = min(255, int(bg[0] + acc1[0] * g1 + acc2[0] * g2))
            g = min(255, int(bg[1] + acc1[1] * g1 + acc2[1] * g2))
            b = min(255, int(bg[2] + acc1[2] * g1 + acc2[2] * g2))
            if step == 1:
                px[x, y] = (r, g, b)
            else:
                for oy in range(step):
                    if y + oy < h:
                        for ox in range(step):
                            if x + ox < w:
                                px[x + ox, y + oy] = (r, g, b)
    return img


def make_icon0():
    img = backdrop(512, 512)
    d = ImageDraw.Draw(img)
    d.rectangle([16, 16, 496, 496], outline=(157, 78, 221), width=4)
    d.rectangle([16, 16, 496, 26], fill=(0, 240, 255))

    # NiNJA / Stealth Status Toast Preview
    d.rectangle([52, 84, 460, 188], fill=(11, 13, 21), outline=(157, 78, 221), width=3)
    d.rectangle([52, 84, 62, 188], fill=(0, 240, 255))
    d.rounded_rectangle([78, 102, 166, 132], radius=4, fill=(0, 240, 255))
    d.rectangle([182, 108, 396, 126], fill=(242, 245, 255))
    d.rectangle([78, 148, 424, 164], fill=(152, 162, 184))

    # Xbox 360 / NXE Achievement Pill Preview
    d.rounded_rectangle([52, 214, 460, 318], radius=48, fill=(14, 20, 16), outline=(40, 184, 40), width=4)
    d.ellipse([72, 234, 136, 298], fill=(16, 124, 16), outline=(40, 184, 40), width=3)
    d.rectangle([158, 246, 370, 266], fill=(255, 255, 255))
    d.rectangle([158, 278, 406, 292], fill=(200, 236, 200))

    f1 = load_font(38)
    f2 = load_font(20)
    lbl = "SMACKD"
    b1 = d.textbbox((0, 0), lbl, font=f1)
    d.text((256 - (b1[2] - b1[0]) // 2, 360), lbl, font=f1, fill=(245, 247, 252))
    sub = "STEALTH & DASH THEMES"
    b2 = d.textbbox((0, 0), sub, font=f2)
    d.text((256 - (b2[2] - b2[0]) // 2, 412), sub, font=f2, fill=(0, 240, 255))

    out = os.path.join(HERE, "icon0.png")
    img.convert("RGB").save(out, format="PNG")
    return out


def make_pic1():
    img = backdrop(1920, 1080)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 46, 1920, 50], fill=(157, 78, 221))
    d.rectangle([0, 1030, 1920, 1034], fill=(0, 240, 255))

    f_title = load_font(86)
    f_sub = load_font(32)
    t1 = "#GETSMACKD  STEALTH STUDIO"
    b1 = d.textbbox((0, 0), t1, font=f_title)
    d.text(((1920 - (b1[2] - b1[0])) // 2, 420), t1, font=f_title, fill=(245, 247, 255))

    t2 = "NiNJA  •  Teapot Live  •  Xbox 360 NXE  •  Blades  •  GTA Online  •  PS5 Obsidian  •  Akatsuki  •  Cyberpunk"
    b2 = d.textbbox((0, 0), t2, font=f_sub)
    d.text(((1920 - (b2[2] - b2[0])) // 2, 540), t2, font=f_sub, fill=(0, 240, 255))

    out = os.path.join(HERE, "pic1.png")
    img.convert("RGB").save(out, format="PNG")
    return out


if __name__ == "__main__":
    print("Generated:", make_icon0(), make_pic1())
