#!/usr/bin/env python3
"""mkpet2.py — authored pixel-art pet (BF1-inspired hooded silhouette) as 4bpp.

Not a photo downscale: every pixel is placed by hand-written code (hood, face
void, eyes, shading bands, rim light). Output: firmware/src/pet2.h (indexed
4bpp, palette of 16) + tools/pet_preview.png (4x nearest, for visual check).

Palette indices (ui.h maps them to RGB565):
  0 bg   1 body-dark  2 body-mid  3 body    4 body-light  5 rim
  6 void 7 eye-white  8 eye-glow  9 halo  10 shade  11 highlight
"""
from PIL import Image
import math

W, H = 96, 112
px = bytearray(W * H)  # index per pixel

def put(x, y, i):
    if 0 <= x < W and 0 <= y < H:
        px[y * W + x] = i

def fill_ellipse(cx, cy, rx, ry, i):
    for y in range(int(cy - ry), int(cy + ry) + 1):
        for x in range(int(cx - rx), int(cx + rx) + 1):
            if ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                put(x, y, i)

def fill_rect(x, y, w, h, i):
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            put(xx, yy, i)

# --- head: hooded dome (slightly asymmetric = hand-made charm) ---
fill_ellipse(48, 42, 30, 28, 3)
# shading: left-lower darker (light from top-right)
fill_ellipse(36, 52, 16, 14, 2)
fill_ellipse(26, 62, 10, 9, 1)
# top-light band
fill_ellipse(52, 24, 20, 10, 4)
fill_ellipse(56, 18, 12, 6, 11)

# --- hood peak: connected 3-2-1 triangle above the dome ---
for k, w in ((0, 3), (1, 2), (2, 2), (3, 1)):
    for x in range(48 - w // 2, 48 + w // 2 + 1):
        put(x, 5 + k, 3)
for k in range(4, 7):  # taper into the dome
    put(48, 5 + k, 4)
    put(48 - 1, 5 + k, 3)
    put(48 + 1, 5 + k, 3)

# --- face void: the dark opening of the hood (where the face would be) ---
fill_ellipse(48, 52, 20, 15, 6)

# --- eyes: big glowing, white core + glow ring (the BF1 identity) ---
for ex in (40, 58):
    fill_ellipse(ex, 50, 5, 6, 8)       # glow
    fill_ellipse(ex, 50, 3, 4, 7)       # white core
    put(ex, 46, 7); put(ex, 54, 7)      # sparkle
    put(ex - 1, 48, 7); put(ex + 1, 52, 7)

# (BF1 is faceless: no mouth — just the void and the eyes)

# --- body: robe trapezoid widening to bottom, 3 shading bands ---
for y in range(70, 104):
    t = (y - 70) / 34
    half = int(20 + t * 14)
    for x in range(48 - half, 48 + half + 1):
        put(x, y, 3)
# left shading (body)
for y in range(70, 104):
    t = (y - 70) / 34
    half = int(20 + t * 14)
    for x in range(48 - half, 48 - half + int(half * 0.55)):
        put(x, y, 2 if x < 48 - half + 6 else 3)
    for x in range(48 - half, 48 - half + max(2, int(half * 0.25))):
        put(x, y, 2)
# right rim light (body)
for y in range(72, 102):
    t = (y - 70) / 34
    half = int(20 + t * 14)
    for k in range(3):
        put(48 + half - k, y, 5 if k == 0 else 4)

# --- bottom edge: soft fade (rounded hem) ---
fill_ellipse(48, 104, 30, 8, 3)
fill_ellipse(48, 106, 26, 6, 2)
fill_ellipse(48, 108, 20, 4, 1)

# --- outline: dark 1px contour everywhere body meets bg ---
p2 = bytes(px)
for y in range(H):
    for x in range(W):
        i = p2[y * W + x]
        if i == 0:
            continue
        for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < W and 0 <= ny < H and p2[ny * W + nx] == 0:
                put(x, y, 1)  # body-dark outline
                break

# restore highlights eaten by outline pass
p3 = bytes(px)
for y in range(H):
    for x in range(W):
        if p3[y * W + x] == 11 and y < 26:
            put(x, y, 11)

# --- render preview with the real device palette (RGB565 -> RGB888) ---
PAL = {
    0: (0x14, 0x0A, 0x28),   # bg
    1: (0x3C, 0x2A, 0x66),   # body-dark / outline
    2: (0x55, 0x37, 0x94),   # body-mid
    3: (0x6B, 0x46, 0xC1),   # body (brand purple)
    4: (0x9F, 0x7A, 0xEA),   # body-light (brand glow)
    5: (0xC4, 0xB5, 0xFD),   # rim
    6: (0x0A, 0x06, 0x18),   # void
    7: (0xFF, 0xFF, 0xFF),   # eye white
    8: (0xE9, 0xD8, 0xFD),   # eye glow (lilac)
    9: (0x9F, 0x7A, 0xEA),   # halo
    10: (0x24, 0x1A, 0x42),  # shade / mouth
    11: (0xE9, 0xD8, 0xFD),  # highlight
}
im = Image.new("RGB", (W, H))
for y in range(H):
    for x in range(W):
        im.putpixel((x, y), PAL[px[y * W + x]])
im.resize((W * 4, H * 4), Image.NEAREST).save("tools/pet_preview.png")

# --- logo: real bf1.png downsampled to a 4bpp 64x74 sprite (LOGO page) ---
# Same 16-color palette the pet uses (ui.h maps indexes at boot). The BF1
# source is a dark hooded figure on transparency: quantize alpha>0 to the
# pet palette by nearest color, background (alpha=0) -> index 0.
LOGO_W, LOGO_H = 64, 74
LOGO = {"w": LOGO_W, "h": LOGO_H, "bits": None}

def build_logo(src="bf1.png"):
    im = Image.open(src).convert("RGBA")
    im = im.crop(im.getbbox()).resize((LOGO_W, LOGO_H), Image.LANCZOS)
    lpx = bytearray(LOGO_W * LOGO_H)
    for y in range(LOGO_H):
        for x in range(LOGO_W):
            r, g, b, a = im.getpixel((x, y))
            if a < 80:
                continue
            # nearest pet-palette color (skip 0=bg, 9=halo; void 6 wins on dark)
            best, bd = 3, 1 << 30
            for idx in (1, 2, 3, 4, 5, 6, 7, 8, 10, 11):
                pr, pg, pb = PAL[idx]
                d = (r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2
                if d < bd:
                    best, bd = idx, d
            lpx[y * LOGO_W + x] = best
    return lpx

def emit_logo(f):
    lpx = build_logo()
    f.write("\n// --- LOGO sprite (real BF1 from zarigata.com, downsampled) ---\n")
    f.write("#define LOGO_W %d\n#define LOGO_H %d\n" % (LOGO_W, LOGO_H))
    f.write("static const uint8_t LOGO_BITS[(LOGO_W * LOGO_H + 1) / 2] PROGMEM = {\n")
    for i in range(0, len(lpx), 32):
        row = ", ".join("0x%02X" % ((lpx[j] << 4) | lpx[j + 1])
                        for j in range(i, min(i + 32, len(lpx) - 1), 2))
        f.write("  " + row + ",\n")
    f.write("};\n")
    # preview strip
    lim = Image.new("RGB", (LOGO_W, LOGO_H), (0x14, 0x0A, 0x28))
    for y in range(LOGO_H):
        for x in range(LOGO_W):
            i_ = lpx[y * LOGO_W + x]
            if i_:
                lim.putpixel((x, y), PAL[i_])
    lim.resize((LOGO_W * 4, LOGO_H * 4), Image.NEAREST).save("tools/logo_preview.png")
    return lpx

# --- emit pet2.h: packed 4bpp + palette table ---
with open("firmware/src/pet2.h", "w") as f:
    f.write("// Zarigata pet v2 — authored pixel-art (BF1-inspired), 4bpp indexed.\n")
    f.write("// Generated by tools/mkpet2.py; do not edit by hand.\n")
    f.write("#pragma once\n#include <Arduino.h>\n\n")
    f.write("#define PET2_W %d\n#define PET2_H %d\n\n" % (W, H))
    f.write("// palette: index -> RGB888 (ui.h converts to RGB565 at boot)\n")
    f.write("static const uint32_t PET2_PAL[12] PROGMEM = {\n")
    for i in range(12):
        r, g, b = PAL[i]
        f.write("  0x%06X,  // %d\n" % ((r << 16) | (g << 8) | b, i))
    f.write("};\n\n")
    f.write("static const uint8_t PET2_BITS[(PET2_W * PET2_H + 1) / 2] PROGMEM = {\n")
    for i in range(0, len(px), 32):  # 16 pixels per line
        row = ", ".join("0x%02X" % ((px[j] << 4) | px[j + 1])
                        for j in range(i, min(i + 32, len(px) - 1), 2))
        f.write("  " + row + ",\n")
    f.write("};\n")
    emit_logo(f)

print("mkpet2: %dx%d -> firmware/src/pet2.h, tools/pet_preview.png" % (W, H))
print("mkpet2: logo %dx%d -> pet2.h, tools/logo_preview.png" % (LOGO_W, LOGO_H))
