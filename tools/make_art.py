"""Generate SaberTemp's ICON0/PIC1 package art with PIL.

Dark dashboard style matching the app: near-black blue panel, a
temperature gauge arc (green -> amber -> red) with a needle, and the
app name. No external assets."""
from PIL import Image, ImageDraw, ImageFont
import math
import os

OUT = os.path.join(os.path.dirname(__file__), "..", "local")
BG = (10, 12, 16)
PANEL = (23, 28, 38)
EDGE = (46, 54, 70)
TEXT = (233, 238, 245)
DIM = (139, 150, 165)
GREEN = (63, 185, 111)
AMBER = (255, 184, 77)
RED = (229, 83, 75)
ACCENT = (88, 166, 255)


def font(size):
    for p in ("/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
              "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"):
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def gauge(d, cx, cy, r, frac):
    """Arc from -210 deg to 30 deg, colored in three zones, needle at frac."""
    start, sweep = -210, 240
    zones = [(0.0, 0.55, GREEN), (0.55, 0.8, AMBER), (0.8, 1.0, RED)]
    for z0, z1, col in zones:
        d.arc([cx - r, cy - r, cx + r, cy + r],
              start + sweep * z0, start + sweep * z1, fill=col, width=max(3, r // 9))
    a = math.radians(start + sweep * frac)
    nx, ny = cx + (r - r // 6) * math.cos(a), cy + (r - r // 6) * math.sin(a)
    d.line([cx, cy, nx, ny], fill=TEXT, width=max(3, r // 12))
    d.ellipse([cx - r // 10, cy - r // 10, cx + r // 10, cy + r // 10], fill=TEXT)


def make_icon0():
    img = Image.new("RGB", (320, 176), BG)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, 319, 175], outline=EDGE, width=2)
    gauge(d, 74, 92, 52, 0.62)
    d.text((140, 52), "SaberTemp", font=font(30), fill=TEXT)
    d.text((142, 92), "PS3 OC TESTER", font=font(15), fill=DIM)
    d.text((142, 118), "by Richard (Saber)", font=font(13), fill=DIM)
    img.save(os.path.join(OUT, "ICON0.PNG"))


def make_pic1():
    img = Image.new("RGB", (1920, 1080), BG)
    d = ImageDraw.Draw(img)
    for i in range(0, 1920, 8):
        d.line([i, 0, i, 1080], fill=(12, 15, 20))
    d.rectangle([120, 120, 1800, 960], fill=PANEL, outline=EDGE, width=3)
    gauge(d, 480, 560, 260, 0.62)
    d.text((860, 380), "SaberTemp", font=font(120), fill=TEXT)
    d.text((864, 530), "OVERCLOCK STABILITY TESTER", font=font(44), fill=ACCENT)
    d.text((864, 610), "CPU / RSX stress tests - live temps - safety ceilings", font=font(36), fill=DIM)
    d.text((864, 680), "by Richard (Saber)", font=font(36), fill=DIM)
    img.save(os.path.join(OUT, "package", "PIC1.PNG"))


if __name__ == "__main__":
    os.makedirs(os.path.join(OUT, "package"), exist_ok=True)
    make_icon0()
    make_pic1()
    print("art written")
