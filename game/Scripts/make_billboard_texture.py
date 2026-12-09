"""Make the trackside billboards: eight made-up sponsors (reinforcement-learning jokes) in
Dela Gothic One, one 1024 x 256 panel each, in a 2 x 4 atlas.

    uv run --with pillow python -I Scripts/make_billboard_texture.py

Writes Content/Textures/billboards.png (2048 x 1024), which WgpRace loads at runtime.
Panel k (0..7) is column k % 2, row k // 2.
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
FONT = os.path.join(ROOT, "Content", "Fonts", "DelaGothicOne-Regular.ttf")
OUT = os.path.join(ROOT, "Content", "Textures", "billboards.png")
PW, PH = 1024, 256

# (background, main text, main colour, small text, small colour, accent)
ADS = [
    ((228, 22, 36), "REWARD+", (255, 255, 255), "報酬で走れ。", (255, 220, 60), (10, 10, 12)),
    ((255, 206, 0), "PPO TYRES", (14, 14, 16), "クリップしても滑らない", (180, 20, 20), (14, 14, 16)),
    ((18, 60, 160), "GRADIENT OIL", (255, 255, 255), "勾配、なめらかに。", (120, 220, 255), (255, 255, 255)),
    ((14, 14, 16), "WEIRD GP", (255, 255, 255), "日用品グランプリ", (232, 24, 40), (232, 24, 40)),
    ((0, 150, 90), "SIM2REAL", (255, 255, 255), "モーターズ", (14, 14, 16), (255, 255, 255)),
    ((245, 245, 245), "ランダム化損保", (20, 40, 140), "どんな摩擦でも安心", (200, 20, 30), (20, 40, 140)),
    ((120, 30, 160), "EPISODE 1M", (255, 255, 255), "100万回転んで、1回走る", (255, 200, 240), (255, 255, 255)),
    ((255, 110, 0), "日用品連盟", (14, 14, 16), "公認レース", (255, 255, 255), (14, 14, 16)),
]


def fit(draw, text, size, width, stroke=0):
    while size > 20:
        font = ImageFont.truetype(FONT, size)
        box = draw.textbbox((0, 0), text, font=font, stroke_width=stroke)
        if box[2] - box[0] <= width:
            return font, box
        size -= 4
    return font, box


img = Image.new("RGB", (PW * 2, PH * 4))
for k, (bg, main, mc, small, sc, accent) in enumerate(ADS):
    panel = Image.new("RGB", (PW, PH), bg)
    d = ImageDraw.Draw(panel)
    # Accent bars top and bottom, a slanted block at the left.
    d.rectangle([0, 0, PW, 12], fill=accent)
    d.rectangle([0, PH - 12, PW, PH], fill=accent)
    d.polygon([(0, 12), (70, 12), (30, PH - 12), (0, PH - 12)], fill=accent)
    layer = Image.new("RGBA", (PW, PH), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    font, box = fit(ld, main, 128 if main.isascii() else 104, PW - 180, stroke=0)
    tw, th = box[2] - box[0], box[3] - box[1]
    ld.text(((PW - tw) / 2 - box[0] + 20, 40 - box[1]), main, font=font, fill=mc)
    sfont, sbox = fit(ld, small, 50, PW - 200)
    sw = sbox[2] - sbox[0]
    ld.text(((PW - sw) / 2 - sbox[0] + 20, PH - 30 - 60 - sbox[1] + 10), small, font=sfont, fill=sc)
    shear = 0.18
    layer = layer.transform(layer.size, Image.AFFINE, (1, shear, -shear * PH / 2, 0, 1, 0), resample=Image.BICUBIC)
    panel.paste(layer, (0, 0), layer)
    img.paste(panel, ((k % 2) * PW, (k // 2) * PH))
img.save(OUT)
print(OUT, img.size)
