#!/usr/bin/env python3
"""genicon.py : write the Chromium-style app icon as HVIF ("ncif") hex for native-shim/app.rdef (stage 6.2b).
An approximation of the Chromium logo (three blue segments around a white ring and a blue centre), drawn
with straight-line paths in HVIF's 64x64 space. The official artwork belongs in the hpkg recipe (stage 10)."""
import math, struct, sys

def coord(v):
    if abs(v - round(v)) < 1e-9 and -32 <= round(v) <= 95:
        return bytes([int(round(v)) + 32])
    val = int((max(-128.0, min(192.0, v)) + 128.0) * 102.0) | 0x8000
    return bytes([val >> 8, val & 255])

C, R, RW, RB = 32.0, 30.0, 13.5, 10.5   # centre, outer radius, white ring, blue centre
def pt(r, deg):
    a = math.radians(deg)
    return (C + r * math.cos(a), C + r * math.sin(a))

def circle(r, n=40):
    return [pt(r, 360.0 * i / n) for i in range(n)]

alpha = math.degrees(math.acos(RW / R))
def segment(phi):
    pts = [pt(R, phi + 120.0 * i / 24) for i in range(25)]      # outer arc phi .. phi+120
    pts.append(pt(RW, phi + 120.0 - alpha))                       # tangent point of the next edge
    pts.append((C, C))
    pts.append(pt(RW, phi - alpha))                               # tangent point of this edge
    return pts

styles = [(0xA8, 0xC7, 0xFA), (0x5E, 0x97, 0xF6), (0x1A, 0x5F, 0xD0), (0xFF, 0xFF, 0xFF), (0x3B, 0x7D, 0xEE)]
paths = [segment(-150.0), segment(-30.0), segment(90.0), circle(RW), circle(RB)]
out = bytearray(b"ncif")
out.append(len(styles))
for r, g, b in styles:
    out += bytes([3, r, g, b])                                    # STYLE_TYPE_SOLID_COLOR_NO_ALPHA
out.append(len(paths))
for p in paths:
    out += bytes([(1 << 1) | (1 << 3), len(p)])                   # CLOSED | NO_CURVES
    for x, y in p:
        out += coord(x) + coord(y)
out.append(len(paths))
for i in range(len(paths)):
    out += bytes([10, i, 1, i, 0])                                # PATH_SOURCE, style i, 1 path (i), no flags
h = out.hex().upper()
lines = ['\t$"%s"' % h[i:i + 64] for i in range(0, len(h), 64)]
sys.stdout.write("resource vector_icon {\n" + "\n".join(lines) + "\n};\n")
