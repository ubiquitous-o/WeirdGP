"""Make the start / finish gate sign: "WEIRD GP" in Dela Gothic One, slanted, white with a
black outline on the gate's red, black stripes at the ends.

    uv run --with pillow python -I Scripts/make_gate_texture.py

Writes Content/Textures/gate_weirdgp.png (2048 x 256), which WgpRace loads at runtime.
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
FONT = os.path.join(ROOT, "Content", "Fonts", "DelaGothicOne-Regular.ttf")
OUT = os.path.join(ROOT, "Content", "Textures", "gate_weirdgp.png")
W, H = 2048, 256
RED = (232, 24, 40)

img = Image.new("RGB", (W, H), RED)
d = ImageDraw.Draw(img)
# Black chevron stripes at both ends.
for x0 in list(range(-40, 260, 70)) + list(range(W - 260, W + 40, 70)):
    d.polygon([(x0, H), (x0 + 30, H), (x0 + 30 + 60, 0), (x0 + 60, 0)], fill=(10, 10, 12))
d.rectangle([0, 0, W, 10], fill=(10, 10, 12))
d.rectangle([0, H - 10, W, H], fill=(10, 10, 12))

# Text on its own layer, then sheared forward for speed.
font = ImageFont.truetype(FONT, 176)
text = "WEIRD GP"
layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
ld = ImageDraw.Draw(layer)
box = ld.textbbox((0, 0), text, font=font, stroke_width=8)
tw, th = box[2] - box[0], box[3] - box[1]
ld.text(((W - tw) / 2 - box[0], (H - th) / 2 - box[1]), text, font=font, fill=(255, 255, 255), stroke_width=8, stroke_fill=(10, 10, 12))
shear = 0.22
layer = layer.transform(layer.size, Image.AFFINE, (1, shear, -shear * H / 2, 0, 1, 0), resample=Image.BICUBIC)
img.paste(layer, (0, 0), layer)
img.save(OUT)
print(OUT, img.size, "text", tw, "x", th)
