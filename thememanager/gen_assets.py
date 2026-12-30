# thememanager/gen_assets.py
# Python 3 + Pillow / 1:1 Xbox 360 & Stealth Server PNG Asset Generator / Host build / SmackdThemes
import math
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT_DIR = os.path.join(ROOT, "assets", "x360")
FONT_PATH = os.path.join(ROOT, "assets", "fonts", "NotoSans-Regular.ttf")


def load_font(sz):
    if os.path.isfile(FONT_PATH):
        return ImageFont.truetype(FONT_PATH, sz)
    return ImageFont.load_default()


def make_wave_bg(fname, base_top, base_bot, glow1, glow2, stripe_col, grid=False):
    sw, sh = 320, 180
    w, h = 1280, 720
    small = Image.new("RGB", (sw, sh), base_top)
    px = small.load()
    for y in range(sh):
        ny = y / float(sh)
        br = base_top[0] + (base_bot[0] - base_top[0]) * ny
        bg = base_top[1] + (base_bot[1] - base_top[1]) * ny
        bb = base_top[2] + (base_bot[2] - base_top[2]) * ny
        for x in range(sw):
            nx = x / float(sw)
            d1 = math.exp(-((nx - 0.50) ** 2 * 3.5 + (ny - 0.42) ** 2 * 5.0)) * 0.65
            d2 = math.exp(-((nx - 0.16) ** 2 * 6.0 + (ny - 0.72) ** 2 * 6.0)) * 0.45
            wave_y = 0.62 - 0.12 * math.sin(nx * 4.2 + 0.4) - 0.05 * math.cos(nx * 8.0)
            ribbon = math.exp(-((ny - wave_y) ** 2) * 140.0) * 0.42
            r = min(255, int(br + glow1[0] * d1 + glow2[0] * d2 + stripe_col[0] * ribbon))
            g = min(255, int(bg + glow1[1] * d1 + glow2[1] * d2 + stripe_col[1] * ribbon))
            b = min(255, int(bb + glow1[2] * d1 + glow2[2] * d2 + stripe_col[2] * ribbon))
            px[x, y] = (r, g, b)

    img = small.resize((w, h), Image.Resampling.BICUBIC)

    d = ImageDraw.Draw(img, "RGBA")
    if grid:
        # Subtle perspective stealth matrix lines on lower horizon
        for gx in range(-600, w + 600, 90):
            d.line([(w // 2 + (gx - w // 2) * 0.25, int(h * 0.58)), (gx, h)],
                   fill=(stripe_col[0], stripe_col[1], stripe_col[2], 42), width=2)
        for gy in range(int(h * 0.60), h, 26):
            d.line([(0, gy), (w, gy)],
                   fill=(glow1[0], glow1[1], glow1[2], 35), width=1)

    # Crisp NXE swoosh arc highlight
    pts = []
    for x in range(0, w + 16, 16):
        nx = x / float(w)
        wy = int((0.62 - 0.12 * math.sin(nx * 4.2 + 0.4) - 0.05 * math.cos(nx * 8.0)) * h)
        pts.append((x, wy))
    d.line(pts, fill=(stripe_col[0], stripe_col[1], stripe_col[2], 145), width=4)

    out = os.path.join(OUT_DIR, fname)
    img.save(out, format="PNG")
    return out


def make_x360_orb(fname="x360_orb.png", accent=(46, 204, 18), glow=(120, 255, 68)):
    sz = 256
    img = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    px = img.load()
    cx = cy = sz / 2.0
    rad = 110.0
    for y in range(sz):
        for x in range(sz):
            dx = (x - cx) / rad
            dy = (y - cy) / rad
            dist = math.sqrt(dx * dx + dy * dy)
            if dist <= 1.0:
                # 3D metallic silver sphere shading
                nz = math.sqrt(max(0.0, 1.0 - dist * dist))
                spec = max(0.0, (-0.35 * dx - 0.55 * dy + 0.75 * nz)) ** 5
                base = 175 + int(55 * nz) - int(65 * max(0.0, dy))
                # Curved Xbox 360 tapering arcs across sphere
                w_tap = 0.10 + 0.14 * (dy * dy)
                curve = 0.13 * math.sin(dy * 2.4)
                arc1 = abs((dx - curve * (1.0 if dy >= 0 else -1.0)) - dy * 0.85)
                arc2 = abs((dx + curve * (1.0 if dy >= 0 else -1.0)) + dy * 0.85)
                in_x = (arc1 < w_tap or arc2 < w_tap) and dist < 0.88 and abs(dy) < 0.84
                rim = dist > 0.90
                if rim:
                    r, g, b = 135 + int(85 * nz), 145 + int(85 * nz), 155 + int(85 * nz)
                elif in_x:
                    inner = max(0.35, 1.0 - min(arc1, arc2) * 3.5)
                    r = min(255, int(accent[0] * (0.65 + 0.65 * inner)))
                    g = min(255, int(accent[1] * (0.65 + 0.65 * inner)))
                    b = min(255, int(accent[2] * (0.65 + 0.65 * inner)))
                else:
                    r = min(255, int(base + spec * 90 + glow[0] * 0.06))
                    g = min(255, int(base + spec * 90 + glow[1] * 0.08))
                    b = min(255, int(base + spec * 90 + glow[2] * 0.06))
                px[x, y] = (r, g, b, 255)
            elif dist <= 1.10:
                alpha = int(max(0.0, (1.10 - dist) / 0.10) * 140)
                px[x, y] = (accent[0], accent[1], accent[2], alpha)
    out = os.path.join(OUT_DIR, fname)
    img.save(out, format="PNG")
    return out


def make_stealth_crest(fname, prim, sec, tag_text):
    sz = 256
    img = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(img, "RGBA")
    # Hex/Octagon dark obsidian shield
    cx, cy = 128, 128
    d.ellipse([14, 14, 242, 242], fill=(10, 12, 18, 255), outline=(prim[0], prim[1], prim[2], 255), width=6)
    d.ellipse([26, 26, 230, 230], outline=(sec[0], sec[1], sec[2], 210), width=3)
    # Crosshair accents
    d.rectangle([124, 14, 132, 46], fill=(sec[0], sec[1], sec[2], 255))
    d.rectangle([124, 210, 132, 242], fill=(sec[0], sec[1], sec[2], 255))
    d.rectangle([14, 124, 46, 132], fill=(prim[0], prim[1], prim[2], 255))
    d.rectangle([210, 124, 242, 132], fill=(prim[0], prim[1], prim[2], 255))
    # Center badge tag
    f = load_font(38 if len(tag_text) <= 5 else 28)
    bb = d.textbbox((0, 0), tag_text, font=f)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    d.text((cx - tw // 2, cy - th // 2 - 4), tag_text, font=f, fill=(255, 255, 255, 255))
    out = os.path.join(OUT_DIR, fname)
    img.save(out, format="PNG")
    return out


def make_achievement_icon():
    sz = 128
    img = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    d = ImageDraw.Draw(img, "RGBA")
    d.ellipse([6, 6, 122, 122], fill=(16, 124, 16, 255), outline=(140, 255, 110, 255), width=4)
    d.ellipse([16, 16, 112, 112], fill=(22, 163, 24, 255))
    f = load_font(56)
    bb = d.textbbox((0, 0), "G", font=f)
    d.text((64 - (bb[2] - bb[0]) // 2, 64 - (bb[3] - bb[1]) // 2 - 8), "G", font=f, fill=(255, 255, 255, 255))
    out = os.path.join(OUT_DIR, "x360_trophy.png")
    img.save(out, format="PNG")
    return out


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    files = [
        make_wave_bg("bg_nxe.png",      (18, 46, 24), (8, 16, 12),   (42, 178, 36), (110, 220, 90), (140, 255, 100), grid=False),
        make_wave_bg("bg_blades.png",   (36, 42, 50), (16, 20, 24),  (95, 165, 20), (242, 101, 34), (160, 215, 45),  grid=False),
        make_wave_bg("bg_metro.png",    (14, 18, 22), (8, 10, 14),   (16, 124, 16), (40, 184, 40),  (93, 201, 18),   grid=True),
        make_wave_bg("bg_ninja.png",    (10, 8, 20),  (6, 6, 12),    (139, 92, 246), (0, 229, 255), (0, 240, 255),   grid=True),
        make_wave_bg("bg_teapot.png",   (16, 14, 14), (8, 8, 10),    (245, 158, 11), (239, 68, 68), (255, 184, 0),   grid=True),
        make_wave_bg("bg_proto.png",    (10, 28, 16), (6, 12, 8),    (34, 197, 94),  (16, 185, 129),(134, 239, 172), grid=False),
        make_wave_bg("bg_xbguard.png",  (8, 14, 30),  (5, 8, 18),    (37, 99, 235),  (56, 189, 248),(56, 189, 248),  grid=True),
        make_wave_bg("bg_tethered.png", (20, 10, 14), (8, 6, 8),     (220, 38, 38),  (226, 232, 240),(255, 59, 92),  grid=True),
        make_x360_orb("x360_orb.png",       (40, 200, 24),  (110, 255, 65)),
        make_x360_orb("orb_ninja.png",      (157, 78, 221), (0, 240, 255)),
        make_x360_orb("orb_teapot.png",     (255, 184, 0),  (255, 65, 54)),
        make_stealth_crest("crest_ninja.png",    (157, 78, 221), (0, 240, 255), "NiNJA"),
        make_stealth_crest("crest_teapot.png",   (255, 184, 0),  (255, 46, 99), "TEAPOT"),
        make_stealth_crest("crest_proto.png",    (34, 197, 94),  (226, 232, 240), "PROTO"),
        make_stealth_crest("crest_xbguard.png",  (37, 99, 235),  (56, 189, 248), "GUARD"),
        make_stealth_crest("crest_tethered.png", (220, 38, 38),  (241, 245, 249), "TETHR"),
        make_achievement_icon(),
    ]
    print("Generated", len(files), "assets in", OUT_DIR)


if __name__ == "__main__":
    main()
