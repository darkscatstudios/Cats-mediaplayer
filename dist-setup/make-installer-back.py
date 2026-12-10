import os
"""Fondo del asistente: degradado morado con halo, pensado para que el texto se lea."""
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = ROOT + r"\dist-setup"

W, H = 900, 620
BG = (10, 6, 18)
ACCENT = (139, 92, 246)

img = Image.new("RGB", (W, H), BG)

# Halo morado arriba a la derecha y otro suave abajo a la izquierda
halo = Image.new("L", (W, H), 0)
d = ImageDraw.Draw(halo)
d.ellipse([W - 330, -260, W + 210, 300], fill=110)
d.ellipse([-260, H - 240, 260, H + 220], fill=55)
halo = halo.filter(ImageFilter.GaussianBlur(90))
layer = Image.new("RGB", (W, H), ACCENT)
img = Image.composite(layer, img, halo)

# Viñeta: oscurece los bordes para que el texto del centro contraste
vig = Image.new("L", (W, H), 0)
dv = ImageDraw.Draw(vig)
dv.rectangle([0, 0, W, H], fill=255)
dv.ellipse([-W * 0.25, -H * 0.25, W * 1.25, H * 1.25], fill=0)
vig = vig.filter(ImageFilter.GaussianBlur(120))
dark = Image.new("RGB", (W, H), (4, 2, 8))
img = Image.composite(dark, img, vig.point(lambda v: int(v * 0.7)))

img.save(OUT + r"\wizard-back.bmp", "BMP")
img.save(OUT + r"\wizard-back-preview.png", "PNG")
print("OK wizard-back.bmp", img.size)
