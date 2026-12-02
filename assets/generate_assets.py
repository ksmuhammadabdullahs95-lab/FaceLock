"""Generates the original FaceLock logo: a padlock whose body is a friendly face.
Outputs: logo.png, FaceLock.ico (16-256px), tile.bmp (128px, used on the Windows sign-in tile), logo.svg is hand-written.
Run: python assets/generate_assets.py   (needs Pillow)"""
from PIL import Image, ImageDraw
import os
S = 1024
def render(size=S):
    sc = 4
    N = size * sc
    img = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    # gradient squircle background (indigo -> cyan)
    grad = Image.new("RGBA", (N, N))
    gp = grad.load()
    c1, c2 = (88, 76, 235), (22, 190, 226)
    for y in range(N):
        for x in range(0, N, 4):
            t = (x + y) / (2 * N)
            col = tuple(int(c1[i] + (c2[i] - c1[i]) * t) for i in range(3)) + (255,)
            for k in range(4):
                gp[x + k, y] = col
    mask = Image.new("L", (N, N), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, N - 1, N - 1), radius=int(N * 0.225), fill=255)
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)
    u = N / 100.0
    white = (255, 255, 255, 255)
    # shackle (arch)
    d.arc((29 * u, 12 * u, 71 * u, 56 * u), 180, 360, fill=white, width=int(6.5 * u))
    d.line((32.2 * u, 34 * u, 32.2 * u, 46 * u), fill=white, width=int(6.5 * u))
    d.line((67.8 * u, 34 * u, 67.8 * u, 46 * u), fill=white, width=int(6.5 * u))
    # lock body = face (rounded rectangle)
    d.rounded_rectangle((21 * u, 42 * u, 79 * u, 88 * u), radius=int(15 * u), fill=white)
    ink = (52, 60, 150, 255)
    # eyes, nose hook, smile
    d.ellipse((36 * u, 54 * u, 43 * u, 63 * u), fill=ink)
    d.ellipse((57 * u, 54 * u, 64 * u, 63 * u), fill=ink)
    d.line((50 * u, 56 * u, 50 * u, 68 * u), fill=ink, width=int(2.6 * u))
    d.line((50 * u, 68 * u, 46.5 * u, 68 * u), fill=ink, width=int(2.6 * u))
    for (cx, cy) in ((50, 56), (50, 68), (46.5, 68)):
        d.ellipse(((cx - 1.3) * u, (cy - 1.3) * u, (cx + 1.3) * u, (cy + 1.3) * u), fill=ink)
    d.arc((38 * u, 62 * u, 62 * u, 79 * u), 25, 155, fill=ink, width=int(3 * u))
    for ang in (25, 155):
        import math
        cx, cy, rx, ry = 50, 70.5, 12, 8.5
        px = cx + rx * math.cos(math.radians(ang)); py = cy + ry * math.sin(math.radians(ang))
        d.ellipse(((px - 1.5) * u, (py - 1.5) * u, (px + 1.5) * u, (py + 1.5) * u), fill=ink)
    return img.resize((size, size), Image.LANCZOS)

here = os.path.dirname(os.path.abspath(__file__))
big = render(1024)
big.save(os.path.join(here, "logo.png"))
sizes = [16, 24, 32, 48, 64, 128, 256]
big.save(os.path.join(here, "FaceLock.ico"), sizes=[(s, s) for s in sizes])
tile = Image.new("RGB", (128, 128), (24, 28, 40))
tile.paste(big.resize((112, 112), Image.LANCZOS), (8, 8), big.resize((112, 112), Image.LANCZOS))
tile.save(os.path.join(here, "tile.bmp"))
print("assets generated")
