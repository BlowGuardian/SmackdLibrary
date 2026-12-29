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


def backdrop(w, h, bg=(8, 11, 24), acc1=(255, 61, 166), acc2=(56, 168, 255)):
    img = Image.new("RGB", (w, h), bg)
    px = img.load()
    step = 2 if w >= 1280 else 1
    for y in range(0, h, step):
        ny = y / float(h)
        for x in range(0, w, step):
            nx = x / float(w)
            g1 = math.exp(-((nx - 0.25) ** 2 + (ny - 0.3) ** 2) * 5.0) * 0.24
            g2 = math.exp(-((nx - 0.78) ** 2 + (ny - 0.7) ** 2) * 5.0) * 0.22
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
    d.rounded_rectangle([18, 18, 494, 494], radius=54, outline=(56, 168, 255), width=4)

    # Mini toast preview cards inside icon
    d.rounded_rectangle([64, 96, 448, 198], radius=24, fill=(20, 26, 42), outline=(40, 184, 40), width=4)
    d.ellipse([88, 118, 146, 176], fill=(16, 124, 16))
    d.rounded_rectangle([168, 126, 360, 144], radius=8, fill=(245, 248, 255))
    d.rounded_rectangle([168, 156, 412, 170], radius=6, fill=(170, 210, 170))

    d.rounded_rectangle([64, 224, 448, 326], radius=24, fill=(12, 15, 30), outline=(155, 92, 255), width=4)
    d.rectangle([64, 224, 80, 326], fill=(0, 229, 255))
    d.rounded_rectangle([104, 252, 340, 270], radius=8, fill=(102, 224, 255))
    d.rounded_rectangle([104, 282, 412, 296], radius=6, fill=(210, 216, 245))

    f = load_font(40)
    lbl = "THEMES"
    bb = d.textbbox((0, 0), lbl, font=f)
    tw = bb[2] - bb[0]
    d.rounded_rectangle([106, 368, 406, 444], radius=18, fill=(255, 61, 166))
    d.text((256 - tw // 2, 382), lbl, font=f, fill=(18, 8, 28))

    out = os.path.join(HERE, "icon0.png")
    img.convert("RGB").save(out, format="PNG")
    return out


def make_pic1():
    img = backdrop(1920, 1080)
    d = ImageDraw.Draw(img)
    f_title = load_font(86)
    f_sub = load_font(34)

    t1 = "#GetSmackd Themes"
    b1 = d.textbbox((0, 0), t1, font=f_title)
    d.text(((1920 - (b1[2] - b1[0])) // 2, 420), t1, font=f_title, fill=(245, 247, 255))

    t2 = "Live PS4 Shell Customizer  •  Xbox 360  •  Stealth Server  •  Custom Toasts"
    b2 = d.textbbox((0, 0), t2, font=f_sub)
    d.text(((1920 - (b2[2] - b2[0])) // 2, 540), t2, font=f_sub, fill=(102, 224, 255))

    out = os.path.join(HERE, "pic1.png")
    img.convert("RGB").save(out, format="PNG")
    return out


if __name__ == "__main__":
    print("Generated:", make_icon0(), make_pic1())
