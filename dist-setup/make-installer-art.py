import os
"""Genera la arte del instalador (BMP para Inno Setup) con la paleta de la app."""
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = ROOT + r"\dist-setup"
ICON = ROOT + r"\assets\icon.ico"

BG_TOP = (27, 16, 48)
BG_BOT = (8, 4, 13)
ACCENT = (139, 92, 246)
ACCENT_SOFT = (167, 139, 250)
TEXT = (236, 230, 245)
DIM = (139, 123, 163)


def font(name, size):
    return ImageFont.truetype(rf"C:\Windows\Fonts\{name}", size)


def gradient(size):
    w, h = size
    img = Image.new("RGB", size, BG_BOT)
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / max(1, h - 1)
        c = tuple(int(BG_TOP[i] + (BG_BOT[i] - BG_TOP[i]) * t) for i in range(3))
        d.line([(0, y), (w, y)], fill=c)
    return img


def add_glow(img, box, strength=0.55, blur=40):
    w, h = img.size
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).ellipse(box, fill=int(255 * strength))
    mask = mask.filter(ImageFilter.GaussianBlur(blur))
    layer = Image.new("RGB", (w, h), ACCENT)
    return Image.composite(layer, img, mask)


def cat(size):
    im = Image.open(ICON).convert("RGBA")
    im = im.resize((size, size), Image.LANCZOS)
    # el icono viene en morado; lo aclaramos para el fondo oscuro
    r, g, b, a = im.split()
    rgb = Image.merge("RGB", (r, g, b))
    px = rgb.load()
    for y in range(size):
        for x in range(size):
            pr, pg, pb = px[x, y]
            if (pr, pg, pb) != (0, 0, 0):
                px[x, y] = (
                    min(255, int(pr * 0.55 + ACCENT_SOFT[0] * 0.45)),
                    min(255, int(pg * 0.55 + ACCENT_SOFT[1] * 0.45)),
                    min(255, int(pb * 0.55 + ACCENT_SOFT[2] * 0.45)),
                )
    rgb.putalpha(a)
    return rgb


def center_text(d, y, text, fnt, fill, width):
    box = d.textbbox((0, 0), text, font=fnt)
    d.text(((width - (box[2] - box[0])) / 2 - box[0], y), text, font=fnt, fill=fill)
    return box[3] - box[1]


# ─── Panel grande 164x314 ───
W, H = 164, 314
img = add_glow(gradient((W, H)), (-70, -110, W + 70, 170), 0.55, 46)
img = add_glow(img, (10, 250, W - 10, 340), 0.25, 30)

logo = cat(86)
img.paste(logo, ((W - 86) // 2, 54), logo)

d = ImageDraw.Draw(img)
f_big = font("segoeuib.ttf", 21)
f_small = font("segoeui.ttf", 9)
f_tiny = font("segoeui.ttf", 8)

y = 158
y += center_text(d, y, "Cats", f_big, TEXT, W) + 2
y += center_text(d, y, "Mediaplayer", f_big, TEXT, W) + 12
center_text(d, y, "by Darks Cat Studios", f_small, DIM, W)

d.line([(52, 262), (W - 52, 262)], fill=(60, 42, 92), width=1)
center_text(d, 270, "v0.1.2 alpha", f_tiny, DIM, W)

img.save(OUT + r"\wizard-large.bmp", "BMP")
img.save(OUT + r"\wizard-large-preview.png", "PNG")

# ─── Icono pequeño 55x55 ───
S = 55
small = Image.new("RGB", (S, S), (10, 6, 18))
d2 = ImageDraw.Draw(small)
d2.rounded_rectangle([2, 2, S - 3, S - 3], radius=12, fill=(28, 18, 48))
d2.rounded_rectangle([2, 2, S - 3, S - 3], radius=12, outline=ACCENT, width=1)
logo_s = cat(34)
small.paste(logo_s, ((S - 34) // 2, (S - 34) // 2), logo_s)
small.save(OUT + r"\wizard-small.bmp", "BMP")
small.save(OUT + r"\wizard-small-preview.png", "PNG")

print("OK: wizard-large.bmp", img.size, "wizard-small.bmp", small.size)
