"""Draws launcher/twisted.ico, Twisted Engine's icon: a tyre in front of a fire. Needs Pillow: python launcher/make_icon.py"""
import math, os
from PIL import Image, ImageDraw, ImageFilter
N = 1024
im = Image.new('RGBA', (N, N), (0, 0, 0, 0)); c = N / 2
glow = Image.new('RGBA', (N, N), (0, 0, 0, 0)); d = ImageDraw.Draw(glow)
for r, col in ((500, (170, 34, 12, 255)), (470, (224, 67, 31, 255)), (440, (255, 154, 60, 255)), (400, (255, 205, 110, 255))):
    # tongues of fire around the rim, longer towards the top
    p = []
    for i in range(720):
        a = 2 * math.pi * i / 720; up = max(0.0, -math.sin(a))
        lick = abs(math.sin(a * 6.5 + 0.6)) ** 1.6 * (0.05 + 0.10 * up)
        rr = min(r * (0.90 + lick), 508); p.append((c + math.cos(a) * rr, c + math.sin(a) * rr))
    d.polygon(p, fill=col)
im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(5))); d = ImageDraw.Draw(im)
def pt(r, a): return c + math.cos(a) * r, c + math.sin(a) * r
R = 385
for i in range(20):
    a = 2 * math.pi * i / 20; w = 0.095
    d.polygon([pt(R * 0.95, a - w), pt(R * 1.07, a - w * 0.8), pt(R * 1.07, a + w * 0.8), pt(R * 0.95, a + w)], fill=(14, 10, 9, 255))
def disc(r, col): d.ellipse([c - r, c - r, c + r, c + r], fill=col)
disc(R, (14, 10, 9, 255)); disc(R * 0.90, (33, 25, 21, 255)); disc(R * 0.70, (90, 66, 52, 255)); disc(R * 0.65, (28, 21, 18, 255))
for i in range(5):
    a = -math.pi / 2 + 2 * math.pi * i / 5
    d.polygon([pt(R * 0.57, a - 0.44 + 0.88 * k / 8) for k in range(9)] + [pt(R * 0.24, a + 0.34 - 0.68 * k / 4) for k in range(5)], fill=(255, 140, 48, 255))
disc(R * 0.17, (14, 10, 9, 255))
im.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'twisted.ico'), sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
if __name__ == '__main__' and os.environ.get('ICON_PNG'): im.save(os.environ['ICON_PNG'])
