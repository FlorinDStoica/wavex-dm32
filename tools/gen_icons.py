#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# WaveX DM-32 app icons, drawn here at 8x and scaled down: 4-bit coverage masks, white on the tile colour.
import math, sys
from PIL import Image, ImageDraw

OUT, PREVIEW = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None
S = 30           # icon size on the radio
K = 8            # supersampling
N = S * K

def new():
    im = Image.new("L", (N, N), 0)
    return im, ImageDraw.Draw(im)

def P(v):        # icon units (0..30) to canvas pixels
    return v * K

def W(v):
    return max(1, int(v * K))

def radio():
    im, d = new()
    d.rounded_rectangle((P(9), P(10), P(21), P(28)), radius=P(2.5), fill=255)
    d.rectangle((P(17), P(3), P(19), P(11)), fill=255)
    d.rounded_rectangle((P(11), P(13), P(19), P(18)), radius=P(1), fill=0)
    for y in (21, 24):
        d.rectangle((P(11.5), P(y), P(18.5), P(y + 1.2)), fill=0)
    for r, t in ((7, 1.8), (11, 1.8)):
        d.arc((P(18 - r), P(7 - r), P(18 + r), P(7 + r)), -60, -10, fill=255, width=W(t))
    return im

def scope():
    im, d = new()
    pts = [(P(2 + x * 0.5), P(15 - 9 * math.sin(x * 0.5) * math.exp(-((x - 26) / 22) ** 2))) for x in range(53)]
    d.line(pts, fill=255, width=W(2.6), joint="curve")
    return im

def scan():
    im, d = new()
    d.ellipse((P(4), P(4), P(21), P(21)), outline=255, width=W(2.8))
    d.line((P(18.5), P(18.5), P(26.5), P(26.5)), fill=255, width=W(3.6))
    return im

def chat():
    im, d = new()
    d.rounded_rectangle((P(3), P(5), P(27), P(21)), radius=P(7), fill=255)
    d.polygon([(P(8), P(19)), (P(6), P(27)), (P(15), P(20))], fill=255)
    return im

def contacts():
    im, d = new()
    d.ellipse((P(10), P(4), P(20), P(14)), fill=255)
    d.pieslice((P(4), P(16), P(26), P(38)), 180, 360, fill=255)
    return im

def recent():
    im, d = new()
    d.ellipse((P(3), P(3), P(27), P(27)), outline=255, width=W(2.6))
    d.line((P(15), P(8), P(15), P(15.5), P(20.5), P(18.5)), fill=255, width=W(2.6), joint="curve")
    return im

def zones():
    im, d = new()
    for k, y in enumerate((19, 13.5, 8)):
        poly = [(P(15), P(y - 5)), (P(27), P(y + 1)), (P(15), P(y + 7)), (P(3), P(y + 1))]
        d.polygon(poly, fill=255 if k == 2 else 0, outline=255, width=W(2.2))
    return im

def channels():
    im, d = new()
    for y in (7, 15, 23):
        d.ellipse((P(3), P(y - 2.5), P(8), P(y + 2.5)), fill=255)
        d.rounded_rectangle((P(11), P(y - 1.6), P(27), P(y + 1.6)), radius=P(1.6), fill=255)
    return im

def gps():
    im, d = new()
    d.ellipse((P(7), P(3), P(23), P(19)), fill=255)
    d.polygon([(P(8.2), P(14)), (P(21.8), P(14)), (P(15), P(27.5))], fill=255)
    d.ellipse((P(12), P(8), P(18), P(14)), fill=0)
    return im

def aprs():
    im, d = new()
    d.polygon([(P(3), P(14)), (P(27), P(4)), (P(19), P(27)), (P(15), P(17))], fill=255)
    d.line((P(15), P(17), P(27), P(4)), fill=0, width=W(1.6))
    return im

def sat():
    im, d = new()
    d.rounded_rectangle((P(11), P(11), P(19), P(19)), radius=P(1.5), fill=255)
    d.polygon([(P(2), P(8)), (P(9), P(1)), (P(14), P(6)), (P(7), P(13))], fill=255)
    d.polygon([(P(16), P(24)), (P(23), P(17)), (P(28), P(22)), (P(21), P(29))], fill=255)
    d.arc((P(14), P(14), P(30), P(30)), 180, 270, fill=255, width=W(2))
    return im

def fm():
    im, d = new()
    d.ellipse((P(4), P(19), P(12), P(26)), fill=255)
    d.ellipse((P(17), P(16), P(25), P(23)), fill=255)
    d.rectangle((P(10), P(5), P(12), P(23)), fill=255)
    d.rectangle((P(23), P(2), P(25), P(20)), fill=255)
    d.polygon([(P(10), P(5)), (P(25), P(2)), (P(25), P(6.5)), (P(10), P(9.5))], fill=255)
    return im

def weather():
    im, d = new()
    for a in range(0, 360, 45):
        x, y = 11 + 8.5 * math.cos(math.radians(a)), 11 + 8.5 * math.sin(math.radians(a))
        d.line((P(11 + 6 * math.cos(math.radians(a))), P(11 + 6 * math.sin(math.radians(a))), P(x), P(y)), fill=255, width=W(1.8))
    d.ellipse((P(6.5), P(6.5), P(15.5), P(15.5)), fill=255)
    d.ellipse((P(10), P(15), P(20), P(25)), fill=255)
    d.ellipse((P(16), P(12), P(28), P(24)), fill=255)
    d.rounded_rectangle((P(9), P(19), P(28), P(27)), radius=P(4), fill=255)
    return im

def repeat():
    im, d = new()
    d.polygon([(P(15), P(9)), (P(21), P(28)), (P(18), P(28)), (P(15), P(18)), (P(12), P(28)), (P(9), P(28))], fill=255)
    d.ellipse((P(13), P(6), P(17), P(10)), fill=255)
    for r in (5.5, 10):
        d.arc((P(15 - r), P(8 - r), P(15 + r), P(8 + r)), 200, 340, fill=255, width=W(1.8))
    return im

def tools():
    im, d = new()
    d.line((P(7), P(23), P(19), P(11)), fill=255, width=W(4.2))
    d.ellipse((P(15), P(3), P(27), P(15)), fill=255)
    d.polygon([(P(19), P(4)), (P(26), P(11)), (P(28), P(2)), (P(21), P(1))], fill=0)
    d.ellipse((P(4), P(20), P(10), P(26)), fill=255)
    return im

def settings():
    im, d = new()
    c = 15
    for a in range(0, 360, 45):
        r = math.radians(a)
        d.line((P(c + 7 * math.cos(r)), P(c + 7 * math.sin(r)), P(c + 12.5 * math.cos(r)), P(c + 12.5 * math.sin(r))), fill=255, width=W(4.6))
    d.ellipse((P(5), P(5), P(25), P(25)), fill=255)
    d.ellipse((P(11), P(11), P(19), P(19)), fill=0)
    return im

def pager():
    im, d = new()
    d.rounded_rectangle((P(3), P(7), P(27), P(24)), radius=P(3), fill=255)
    d.rounded_rectangle((P(6), P(10), P(24), P(16)), radius=P(1), fill=0)
    for x in (8, 13, 18):
        d.ellipse((P(x), P(18.5), P(x + 3), P(21.5)), fill=0)
    return im

def p25():
    im, d = new()
    d.polygon([(P(15), P(2)), (P(27), P(7)), (P(25), P(18)), (P(15), P(28)), (P(5), P(18)), (P(3), P(7))], fill=255)
    d.line((P(9), P(15), P(14), P(20), P(22), P(10)), fill=0, width=W(2.8), joint="curve")
    return im

def dual():
    im, d = new()
    d.line((P(4), P(10), P(25), P(10)), fill=255, width=W(2.8))
    d.polygon([(P(26), P(10)), (P(20), P(5)), (P(20), P(15))], fill=255)
    d.line((P(26), P(20), P(5), P(20)), fill=255, width=W(2.8))
    d.polygon([(P(4), P(20)), (P(10), P(15)), (P(10), P(25))], fill=255)
    return im

def game():
    im, d = new()
    d.rounded_rectangle((P(2), P(8), P(28), P(23)), radius=P(7), fill=255)
    d.rectangle((P(7), P(13.5), P(13), P(16)), fill=0)     # the cross
    d.rectangle((P(8.8), P(11.5), P(11.2), P(18)), fill=0)
    for x, y in ((20, 14), (24, 16.5)):                      # two buttons
        d.ellipse((P(x - 1.7), P(y - 1.7), P(x + 1.7), P(y + 1.7)), fill=0)
    return im

def mail():        # EA7JRS: MESSAGES, an envelope
    im, d = new()
    d.rounded_rectangle((P(3), P(7), P(27), P(23)), radius=P(2.5), fill=255)
    d.line((P(4.2), P(8.6), P(15), P(16.6), P(25.8), P(8.6)), fill=0, width=W(2.2), joint="curve")
    return im

def phone():
    # a handset at 45 degrees: two ear/mouth pads joined by a curved grip
    im, d = new()
    big = Image.new("L", (N, N), 0); g = ImageDraw.Draw(big)
    g.rounded_rectangle((P(4), P(11), P(26), P(19)), radius=P(4), fill=255)      # the grip
    g.rounded_rectangle((P(2), P(13), P(10), P(24)), radius=P(3), fill=255)      # ear pad
    g.rounded_rectangle((P(20), P(13), P(28), P(24)), radius=P(3), fill=255)     # mouth pad
    g.rectangle((P(10), P(17), P(20), P(26)), fill=0)
    r = big.rotate(-135 + 180, resample=Image.BICUBIC, center=(N / 2, N / 2))
    x0, y0, x1, y1 = r.getbbox()                     # centred on its own ink, not the canvas
    out = Image.new("L", (N, N), 0)
    out.paste(r.crop((x0, y0, x1, y1)), ((N - (x1 - x0)) // 2, (N - (y1 - y0)) // 2))
    return out

def image():      # SSTV: a picture (frame, sun, mountains)
    im, d = new()
    d.rounded_rectangle((P(3), P(6), P(27), P(24)), radius=P(2.5), fill=255)
    d.rounded_rectangle((P(5.5), P(8.5), P(24.5), P(21.5)), radius=P(1), fill=0)
    d.ellipse((P(17.5), P(10.5), P(21.5), P(14.5)), fill=255)
    d.polygon([(P(5.5), P(21.5)), (P(12), P(13)), (P(16.5), P(18.5)), (P(19), P(16)), (P(24.5), P(21.5))], fill=255)
    return im

def sonde403():   # Sonde403: weather balloon with payload box
    im, d = new()
    d.ellipse((P(8.5), P(2.5), P(21.5), P(15.5)), fill=255)
    d.polygon([(P(12.5), P(15)), (P(17.5), P(15)), (P(15), P(17.5))], fill=255)
    d.line((P(15), P(17.5), P(15), P(21.5)), fill=255, width=W(1.6))
    d.rounded_rectangle((P(11), P(21.5), P(19), P(27.5)), radius=P(1.5), fill=255)
    return im

def ism433():     # ISM433: antenna tower with symmetric RF waves
    im, d = new()
    d.line((P(15), P(11), P(15), P(26)), fill=255, width=W(2.4))
    d.line((P(10), P(26), P(20), P(26)), fill=255, width=W(2.2))
    d.ellipse((P(12.5), P(7.5), P(17.5), P(12.5)), fill=255)
    d.arc((P(8), P(4), P(22), P(18)), 135, 225, fill=255, width=W(2))
    d.arc((P(8), P(4), P(22), P(18)), 315, 45, fill=255, width=W(2))
    d.arc((P(4), P(1), P(26), P(21)), 135, 225, fill=255, width=W(2))
    d.arc((P(4), P(1), P(26), P(21)), 315, 45, fill=255, width=W(2))
    return im

ICONS = [("radio", radio), ("scope", scope), ("scan", scan), ("chat", chat), ("contacts", contacts),
         ("recent", recent), ("zones", zones), ("channels", channels), ("gps", gps), ("aprs", aprs), ("sat", sat),
         ("fm", fm), ("weather", weather), ("repeat", repeat), ("tools", tools), ("settings", settings),
         ("pager", pager), ("p25", p25), ("dual", dual), ("game", game), ("phone", phone), ("image", image), ("mail", mail),
         ("sonde403", sonde403), ("ism433", ism433)]

def pack(im, s):
    b = bytearray()
    for y in range(s):
        row = [im.getpixel((x, y)) >> 4 for x in range(s)]
        for i in range(0, s, 2):
            b.append((row[i] << 4) | row[i + 1])
    return b

masks, small = [], []
SS = 20
for name, fn in ICONS:
    big = fn()
    im = big.resize((S, S), Image.LANCZOS)
    masks.append((name, pack(im, S), im))
    small.append(pack(big.resize((SS, SS), Image.LANCZOS), SS))

with open(OUT, "w") as f:
    f.write("// SPDX-License-Identifier: GPL-3.0-or-later\n// Generated by tools/gen_icons.py. Do not edit.\n#pragma once\n#include <stdint.h>\n")
    f.write(f"#define ICON_SIZE {S}\nenum {{ " + ", ".join("IC_" + n.upper() for n, _, _ in masks) + ", IC_COUNT };\n")
    f.write(f"#define ICON_SMALL {SS}\n")
    f.write(f"extern const uint8_t icons[IC_COUNT][{S * S // 2}];\n")
    f.write(f"extern const uint8_t icons_small[IC_COUNT][{SS * SS // 2}];\n")
    f.write(f"\n#ifdef UI_ASSETS_IMPLEMENTATION\nconst uint8_t icons[IC_COUNT][{S * S // 2}] = {{\n")
    for n, b, _ in masks:
        f.write("\t{" + ",".join(str(x) for x in b) + "},\t// " + n + "\n")
    f.write("};\n")
    f.write(f"const uint8_t icons_small[IC_COUNT][{SS * SS // 2}] = {{\n")
    for b in small:
        f.write("\t{" + ",".join(str(x) for x in b) + "},\n")
    f.write("};\n#endif\n")
if PREVIEW:
    sheet = Image.new("RGB", (len(masks) * 44, 44), (10, 132, 255))
    for k, (_, _, im) in enumerate(masks):
        sheet.paste((255, 255, 255), (k * 44 + 7, 7), im)
    sheet.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST).save(PREVIEW)
print(len(masks), "icons")
