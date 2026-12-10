"""Arte de la portada propia del instalador: banner y botones dibujados."""
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = r"C:\DEV\CatsMediaplayerWeb - Copy"
OUT = ROOT + r"\dist-setup"
ICON = ROOT + r"\assets\icon.ico"

BG = (10, 6, 18)
ACCENT = (139, 92, 246)
ACCENT_DEEP = (109, 40, 217)
TEXT = (236, 230, 245)
DIM = (139, 123, 163)


def font(name, size):
    return ImageFont.truetype(rf"C:\Windows\Fonts\{name}", size)


def cat_px(size):
    im = Image.open(ICON).convert("RGBA").resize((size, size), Image.LANCZOS)
    px = im.load()
    for y in range(size):
        for x in range(size):
            r, g, b, a = px[x, y]
            if a and (r, g, b) != (0, 0, 0):
                px[x, y] = (min(255, int(r * .5 + 167 * .5)),
                            min(255, int(g * .5 + 139 * .5)),
                            min(255, int(b * .5 + 250 * .5)), a)
    return im


# ─── Banner 550x96 ───
W, H = 550, 96
ban = Image.new("RGB", (W, H), BG)
d = ImageDraw.Draw(ban)
for x in range(W):
    t = x / (W - 1)
    r = int(30 + (12 - 30) * t)
    g = int(17 + (7 - 17) * t)
    b = int(54 + (22 - 54) * t)
    d.line([(x, 0), (x, H)], fill=(r, g, b))

glow = Image.new("L", (W, H), 0)
ImageDraw.Draw(glow).ellipse([-60, -70, 220, 160], fill=70)
glow = glow.filter(ImageFilter.GaussianBlur(42))
ban = Image.composite(Image.new("RGB", (W, H), ACCENT), ban, glow)

logo = cat_px(58)
ban.paste(logo, (16, 19), logo)

d = ImageDraw.Draw(ban)
d.text((86, 26), "Cats Mediaplayer", font=font("segoeuib.ttf", 21), fill=TEXT)
d.text((88, 54), "by Darks Cat Studios", font=font("segoeui.ttf", 9), fill=DIM)

# línea inferior de acento
d.rectangle([0, H - 2, W, H], fill=ACCENT_DEEP)

ban.save(OUT + r"\welcome-banner.bmp", "BMP")
ban.save(OUT + r"\welcome-banner-preview.png", "PNG")


def boton(nombre, texto, ancho, alto, relleno, texto_color, borde=None, hover=False):
    im = Image.new("RGB", (ancho, alto), BG)
    d = ImageDraw.Draw(im)
    r = alto // 2
    d.rounded_rectangle([0, 0, ancho - 1, alto - 1], radius=r, fill=relleno,
                        outline=borde or relleno, width=1)
    if hover:
        d.rounded_rectangle([0, 0, ancho - 1, alto - 1], radius=r, outline=(196, 181, 253), width=1)
    f = font("segoeuib.ttf", 11)
    box = d.textbbox((0, 0), texto, font=f)
    d.text(((ancho - (box[2] - box[0])) / 2 - box[0],
            (alto - (box[3] - box[1])) / 2 - box[1]), texto, font=f, fill=texto_color)
    im.save(OUT + rf"\{nombre}.bmp", "BMP")
    im.save(OUT + rf"\{nombre}-preview.png", "PNG")


# píldora morada con degradado simulado por franjas
def boton_degradado(nombre, texto, ancho, alto):
    im = Image.new("RGB", (ancho, alto), BG)
    d = ImageDraw.Draw(im)
    r = alto // 2
    grad = Image.new("RGB", (ancho, alto), ACCENT)
    gd = ImageDraw.Draw(grad)
    for x in range(ancho):
        t = x / (ancho - 1)
        gd.line([(x, 0), (x, alto)],
                fill=(int(109 + (139 - 109) * t),
                      int(40 + (92 - 40) * t),
                      int(217 + (246 - 217) * t)))
    mask = Image.new("L", (ancho, alto), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, ancho - 1, alto - 1], radius=r, fill=255)
    im.paste(grad, (0, 0), mask)
    f = font("segoeuib.ttf", 11)
    box = d.textbbox((0, 0), texto, font=f)
    d.text(((ancho - (box[2] - box[0])) / 2 - box[0],
            (alto - (box[3] - box[1])) / 2 - box[1]), texto, font=f, fill=(255, 255, 255))
    im.save(OUT + rf"\{nombre}.bmp", "BMP")
    im.save(OUT + rf"\{nombre}-preview.png", "PNG")


boton_degradado("btn-instalar", "Instalar ahora", 200, 44)
boton("btn-salir", "Salir", 110, 44, BG, DIM, borde=(60, 42, 92))
print("OK banner + botones")

# ─── Variantes para el instalador claro (fondo blanco) ───
def _claro():
    from PIL import Image, ImageDraw, ImageFont
    OUT = r"C:\DEV\CatsMediaplayerWeb - Copy\dist-setup"
    ROOT = r"C:\DEV\CatsMediaplayerWeb - Copy"
    W, H = 200, 44
    im = Image.new("RGB", (W, H), (255, 255, 255))
    d = ImageDraw.Draw(im)
    grad = Image.new("RGB", (W, H), (139, 92, 246))
    gd = ImageDraw.Draw(grad)
    for x in range(W):
        t = x / (W - 1)
        gd.line([(x, 0), (x, H)], fill=(int(109 + 30 * t), int(40 + 52 * t), int(217 + 29 * t)))
    mask = Image.new("L", (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, W - 1, H - 1], radius=H // 2, fill=255)
    im.paste(grad, (0, 0), mask)
    f = ImageFont.truetype(r"C:\Windows\Fonts\segoeuib.ttf", 11)
    box = d.textbbox((0, 0), "Instalar ahora", font=f)
    d.text(((W - (box[2] - box[0])) / 2 - box[0], (H - (box[3] - box[1])) / 2 - box[1]),
           "Instalar ahora", font=f, fill=(255, 255, 255))
    im.save(OUT + r"\btn-instalar-claro.bmp", "BMP")

    logo = Image.open(ROOT + r"\assets\icon.ico").convert("RGBA").resize((34, 34), Image.LANCZOS)
    px = logo.load()
    for y in range(34):
        for x in range(34):
            r, g, b, a = px[x, y]
            if a and (r, g, b) != (0, 0, 0):
                px[x, y] = (min(255, int(r * .5 + 167 * .5)), min(255, int(g * .5 + 139 * .5)),
                            min(255, int(b * .5 + 250 * .5)), a)
    S = 55
    ic = Image.new("RGB", (S, S), (245, 243, 255))
    di = ImageDraw.Draw(ic)
    di.rounded_rectangle([2, 2, S - 3, S - 3], radius=12, fill=(28, 18, 48))
    di.rounded_rectangle([2, 2, S - 3, S - 3], radius=12, outline=(139, 92, 246), width=1)
    ic.paste(logo, ((S - 34) // 2, (S - 34) // 2), logo)
    ic.save(OUT + r"\wizard-small-claro.bmp", "BMP")


_claro()
print("variantes claras OK")
