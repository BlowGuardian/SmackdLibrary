# tools/gen_assets.py
# Python 3 + Pillow / Branding & UI asset generator / Host build / PS4 sce_sys & /app0/assets
import os
import math
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_PATH = os.path.join(ROOT, "assets", "fonts", "NotoSans-Regular.ttf")


def load_font(size):
    if os.path.isfile(FONT_PATH):
        return ImageFont.truetype(FONT_PATH, size)
    return ImageFont.load_default()


def draw_glow_backdrop(w, h, cx, cy, radius, bg=(10, 13, 22), accent=(255, 46, 99)):
    img = Image.new("RGB", (w, h), bg)
    px = img.load()
    inv_r2 = 1.0 / (radius * radius)
    step = 2 if w >= 1280 else 1
    for y in range(0, h, step):
        dy = y - cy
        dy2 = dy * dy
        for x in range(0, w, step):
            dx = x - cx
            d2 = (dx * dx + dy2) * inv_r2
            glow = math.exp(-d2 * 2.2) * 0.28
            vign = max(0.0, 1.0 - (abs(x - w * 0.5) / (w * 0.65)) ** 2 * 0.35 - (abs(y - h * 0.5) / (h * 0.65)) ** 2 * 0.35)
            r = min(255, int(bg[0] * vign + accent[0] * glow))
            g = min(255, int(bg[1] * vign + accent[1] * glow))
            b = min(255, int(bg[2] * vign + accent[2] * glow + 10 * glow))
            if step == 1:
                px[x, y] = (r, g, b)
            else:
                for oy in range(step):
                    if y + oy < h:
                        for ox in range(step):
                            if x + ox < w:
                                px[x + ox, y + oy] = (r, g, b)
    return img


def draw_shelf_s_mark(draw, cx, cy, scale, accent=(255, 46, 99), accent2=(255, 107, 139), shelf=(34, 42, 66)):
    # Bold shelf bars behind the S mark
    bar_w = int(280 * scale)
    bar_h = int(24 * scale)
    gap = int(76 * scale)
    for idx, off in enumerate((-gap, 0, gap)):
        y0 = cy + off - bar_h // 2
        x0 = cx - bar_w // 2
        fill = shelf if idx != 1 else (48, 58, 90)
        draw.rounded_rectangle([x0, y0, x0 + bar_w, y0 + bar_h], radius=int(10 * scale), fill=fill)
        # Small accent spine ticks on shelf
        tick_w = int(14 * scale)
        tick_x = x0 + int((26 + idx * 34) * scale)
        draw.rounded_rectangle([tick_x, y0 - int(10 * scale), tick_x + tick_w, y0 + bar_h], radius=int(4 * scale), fill=accent2)

    # Geometric bold "S" ribbon
    sw = int(188 * scale)
    sh = int(236 * scale)
    t = int(42 * scale)
    x0 = cx - sw // 2
    y0 = cy - sh // 2
    x1 = cx + sw // 2
    y1 = cy + sh // 2
    ym = cy

    # Top bar + left vertical + middle bar + right vertical + bottom bar
    draw.rounded_rectangle([x0, y0, x1, y0 + t], radius=int(14 * scale), fill=accent)
    draw.rounded_rectangle([x0, y0, x0 + t, ym + t // 2], radius=int(14 * scale), fill=accent)
    draw.rounded_rectangle([x0, ym - t // 2, x1, ym + t // 2], radius=int(14 * scale), fill=accent2)
    draw.rounded_rectangle([x1 - t, ym - t // 2, x1, y1], radius=int(14 * scale), fill=accent)
    draw.rounded_rectangle([x0, y1 - t, x1, y1], radius=int(14 * scale), fill=accent)


def make_icon0():
    # Strictly 512x512 24-bit RGB (no alpha)
    img = draw_glow_backdrop(512, 512, 256, 220, 260, bg=(11, 14, 23), accent=(255, 46, 99))
    draw = ImageDraw.Draw(img)

    # Subtle outer frame
    draw.rounded_rectangle([18, 18, 494, 494], radius=56, outline=(36, 44, 68), width=4)
    draw_shelf_s_mark(draw, 256, 214, 1.0)

    # #Get Smackd badge
    f_tag = load_font(34)
    label = "#Get Smackd"
    bbox = draw.textbbox((0, 0), label, font=f_tag)
    tw = bbox[2] - bbox[0]
    th = bbox[3] - bbox[1]
    bx = 256 - (tw + 48) // 2
    by = 398
    draw.rounded_rectangle([bx, by, bx + tw + 48, by + th + 24], radius=16, fill=(24, 30, 48), outline=(255, 46, 99), width=3)
    draw.text((256 - tw // 2, by + 6), label, font=f_tag, fill=(245, 248, 255))

    out = os.path.join(ROOT, "sce_sys", "icon0.png")
    img.convert("RGB").save(out, format="PNG")
    return out


def make_pic1_and_splash():
    img = draw_glow_backdrop(1920, 1080, 960, 470, 620, bg=(9, 12, 20), accent=(255, 46, 99))
    draw = ImageDraw.Draw(img)

    # Subtle architectural shelf grid lines
    for y in range(120, 1080, 180):
        draw.line([(80, y), (1840, y)], fill=(19, 25, 40), width=2)
    for x in range(160, 1920, 320):
        draw.line([(x, 80), (x, 1000)], fill=(16, 21, 34), width=1)

    # Big #Get Smackd watermark
    f_wm = load_font(176)
    wm = "#Get Smackd"
    wb = draw.textbbox((0, 0), wm, font=f_wm)
    ww = wb[2] - wb[0]
    draw.text(((1920 - ww) // 2, 430), wm, font=f_wm, fill=(28, 34, 52))

    # Central emblem + SmackdLibrary title
    draw_shelf_s_mark(draw, 960, 340, 0.85)
    f_title = load_font(78)
    f_sub = load_font(34)

    t1 = "SmackdLibrary"
    b1 = draw.textbbox((0, 0), t1, font=f_title)
    draw.text(((1920 - (b1[2] - b1[0])) // 2, 540), t1, font=f_title, fill=(244, 247, 255))

    t2 = "#Get Smackd  •  PS4 FPKG Catalog, Mods & Cheats"
    b2 = draw.textbbox((0, 0), t2, font=f_sub)
    draw.text(((1920 - (b2[2] - b2[0])) // 2, 645), t2, font=f_sub, fill=(255, 92, 138))

    pic1 = os.path.join(ROOT, "sce_sys", "pic1.png")
    splash = os.path.join(ROOT, "assets", "images", "splash.png")
    img.convert("RGB").save(pic1, format="PNG")
    img.convert("RGB").save(splash, format="PNG")
    return pic1, splash


def make_placeholder_cover():
    img = draw_glow_backdrop(256, 256, 128, 128, 140, bg=(16, 20, 33), accent=(255, 46, 99))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle([8, 8, 248, 248], radius=18, outline=(46, 56, 84), width=3)
    draw_shelf_s_mark(draw, 128, 114, 0.45)
    f = load_font(20)
    txt = "#Get Smackd"
    bb = draw.textbbox((0, 0), txt, font=f)
    draw.text(((256 - (bb[2] - bb[0])) // 2, 202), txt, font=f, fill=(180, 192, 220))
    out = os.path.join(ROOT, "assets", "images", "placeholder_cover.png")
    img.convert("RGB").save(out, format="PNG")
    return out


if __name__ == "__main__":
    p_icon = make_icon0()
    p_pic1, p_splash = make_pic1_and_splash()
    p_cov = make_placeholder_cover()
    print("Generated:", p_icon, p_pic1, p_splash, p_cov)
