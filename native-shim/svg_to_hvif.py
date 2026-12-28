#!/usr/bin/env python3
"""Convert the official Chromium product_logo.svg to HVIF rdef for Haiku.

The Chromium logo is a small set of filled cubic paths on a 256x256 canvas.
HVIF uses a 64x64 canvas, so coordinates are scaled by 1/4. Output is a
resource vector_icon block suitable for app.rdef.
"""
from __future__ import annotations

import argparse
import math
import re
import sys
from pathlib import Path

# HVIF constants (Haiku FlatIconFormat.h)
STYLE_SOLID_COLOR = 1
STYLE_SOLID_COLOR_NO_ALPHA = 3
PATH_FLAG_CLOSED = 1 << 1
PATH_FLAG_NO_CURVES = 1 << 3
SHAPE_PATH_SOURCE = 10

TOKEN = re.compile(
    r"([MmCcSsLlHhVvAaZz])|([+-]?(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?)"
)


def write_coord(coord: float) -> bytes:
    if coord < -128.0:
        coord = -128.0
    if coord > 192.0:
        coord = 192.0
    if int(coord * 100.0) == int(coord) * 100 and -32.0 <= coord <= 95.0:
        return bytes([int(coord + 32.0) & 0xFF])
    value = int((coord + 128.0) * 102.0) | 0x8000
    return bytes([(value >> 8) & 0xFF, value & 0xFF])


def parse_color(fill: str) -> tuple[int, int, int, int]:
    fill = fill.strip()
    if fill.startswith("#") and len(fill) == 7:
        return (int(fill[1:3], 16), int(fill[3:5], 16), int(fill[5:7], 16), 255)
    if fill.startswith("#") and len(fill) == 4:
        return (
            int(fill[1] * 2, 16),
            int(fill[2] * 2, 16),
            int(fill[3] * 2, 16),
            255,
        )
    raise ValueError(f"unsupported fill {fill!r}")


def tokenize(d: str) -> list:
    tokens = []
    for cmd, num in TOKEN.findall(d):
        tokens.append(cmd if cmd else float(num))
    return tokens


def arc_to_cubics(x1, y1, rx, ry, phi_deg, large, sweep, x2, y2):
    """Convert an SVG elliptical arc to cubic Bezier segments."""
    if rx == 0 or ry == 0:
        return [((x1, y1), (x2, y2), (x2, y2), (x2, y2))]
    phi = math.radians(phi_deg % 360.0)
    cos_phi, sin_phi = math.cos(phi), math.sin(phi)
    dx = (x1 - x2) / 2.0
    dy = (y1 - y2) / 2.0
    x1p = cos_phi * dx + sin_phi * dy
    y1p = -sin_phi * dx + cos_phi * dy
    rx, ry = abs(rx), abs(ry)
    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if lam > 1.0:
        s = math.sqrt(lam)
        rx *= s
        ry *= s
    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    coef = 0.0 if den == 0 else math.sqrt(max(0.0, num / den))
    if large == sweep:
        coef = -coef
    cxp = coef * (rx * y1p) / ry
    cyp = coef * -(ry * x1p) / rx
    cx = cos_phi * cxp - sin_phi * cyp + (x1 + x2) / 2.0
    cy = sin_phi * cxp + cos_phi * cyp + (y1 + y2) / 2.0

    def angle(ux, uy, vx, vy):
        n = math.hypot(ux, uy) * math.hypot(vx, vy)
        if n == 0:
            return 0.0
        c = max(-1.0, min(1.0, (ux * vx + uy * vy) / n))
        a = math.acos(c)
        if ux * vy - uy * vx < 0:
            a = -a
        return a

    theta1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dtheta = angle(
        (x1p - cxp) / rx,
        (y1p - cyp) / ry,
        (-x1p - cxp) / rx,
        (-y1p - cyp) / ry,
    )
    if sweep == 0 and dtheta > 0:
        dtheta -= 2 * math.pi
    elif sweep == 1 and dtheta < 0:
        dtheta += 2 * math.pi

    segments = max(1, int(math.ceil(abs(dtheta) / (math.pi / 2.0))))
    delta = dtheta / segments
    t = 8.0 / 3.0 * math.sin(delta / 4.0) * math.sin(delta / 4.0) / math.sin(delta / 2.0)
    out = []
    for i in range(segments):
        th1 = theta1 + i * delta
        th2 = th1 + delta
        cos1, sin1 = math.cos(th1), math.sin(th1)
        cos2, sin2 = math.cos(th2), math.sin(th2)
        e1x = cx + rx * cos_phi * cos1 - ry * sin_phi * sin1
        e1y = cy + rx * sin_phi * cos1 + ry * cos_phi * sin1
        e2x = cx + rx * cos_phi * cos2 - ry * sin_phi * sin2
        e2y = cy + rx * sin_phi * cos2 + ry * cos_phi * sin2
        d1x = -rx * cos_phi * sin1 - ry * sin_phi * cos1
        d1y = -rx * sin_phi * sin1 + ry * cos_phi * cos1
        d2x = -rx * cos_phi * sin2 - ry * sin_phi * cos2
        d2y = -rx * sin_phi * sin2 + ry * cos_phi * cos2
        out.append(
            (
                (e1x, e1y),
                (e1x + t * d1x, e1y + t * d1y),
                (e2x - t * d2x, e2y - t * d2y),
                (e2x, e2y),
            )
        )
    return out


def parse_path(d: str, scale: float) -> list[tuple[tuple[float, float], tuple[float, float], tuple[float, float]]]:
    """Return HVIF curve points: (point, point_in, point_out)."""
    tokens = tokenize(d)
    i = 0
    cx = cy = 0.0
    start = (0.0, 0.0)
    # Each entry is a node with in/out handles. We build nodes as we walk.
    nodes: list[dict] = []

    def add_node(x, y, pin=None, pout=None):
        nodes.append(
            {
                "p": (x, y),
                "in": pin if pin is not None else (x, y),
                "out": pout if pout is not None else (x, y),
            }
        )

    cmd = None
    prev_cubic_out = None
    while i < len(tokens):
        t = tokens[i]
        if isinstance(t, str):
            cmd = t
            i += 1
            if cmd in "Zz":
                cx, cy = start
                prev_cubic_out = None
                continue
        if cmd is None:
            raise ValueError("path missing command")
        rel = cmd.islower()
        c = cmd.upper()
        if c == "M":
            x, y = tokens[i], tokens[i + 1]
            i += 2
            if rel:
                x += cx
                y += cy
            cx, cy = x, y
            start = (cx, cy)
            add_node(cx * scale, cy * scale)
            cmd = "l" if rel else "L"
            prev_cubic_out = None
        elif c == "L":
            x, y = tokens[i], tokens[i + 1]
            i += 2
            if rel:
                x += cx
                y += cy
            # Straight line: handles sit on the endpoints.
            if nodes:
                nodes[-1]["out"] = (cx * scale, cy * scale)
            cx, cy = x, y
            add_node(cx * scale, cy * scale)
            prev_cubic_out = None
        elif c == "H":
            x = tokens[i]
            i += 1
            if rel:
                x += cx
            if nodes:
                nodes[-1]["out"] = (cx * scale, cy * scale)
            cx = x
            add_node(cx * scale, cy * scale)
            prev_cubic_out = None
        elif c == "V":
            y = tokens[i]
            i += 1
            if rel:
                y += cy
            if nodes:
                nodes[-1]["out"] = (cx * scale, cy * scale)
            cy = y
            add_node(cx * scale, cy * scale)
            prev_cubic_out = None
        elif c == "C":
            x1, y1, x2, y2, x, y = tokens[i : i + 6]
            i += 6
            if rel:
                x1 += cx
                y1 += cy
                x2 += cx
                y2 += cy
                x += cx
                y += cy
            if not nodes:
                add_node(cx * scale, cy * scale)
            nodes[-1]["out"] = (x1 * scale, y1 * scale)
            cx, cy = x, y
            add_node(cx * scale, cy * scale, pin=(x2 * scale, y2 * scale))
            prev_cubic_out = (x2, y2)
        elif c == "S":
            x2, y2, x, y = tokens[i : i + 4]
            i += 4
            if rel:
                x2 += cx
                y2 += cy
                x += cx
                y += cy
            if prev_cubic_out is None:
                x1, y1 = cx, cy
            else:
                x1 = 2 * cx - prev_cubic_out[0]
                y1 = 2 * cy - prev_cubic_out[1]
            if not nodes:
                add_node(cx * scale, cy * scale)
            nodes[-1]["out"] = (x1 * scale, y1 * scale)
            cx, cy = x, y
            add_node(cx * scale, cy * scale, pin=(x2 * scale, y2 * scale))
            prev_cubic_out = (x2, y2)
        elif c == "A":
            rx, ry, phi, large, sweep, x, y = tokens[i : i + 7]
            i += 7
            if rel:
                x += cx
                y += cy
            for _p1, c1, c2, p2 in arc_to_cubics(
                cx, cy, rx, ry, phi, int(large), int(sweep), x, y
            ):
                if not nodes:
                    add_node(cx * scale, cy * scale)
                nodes[-1]["out"] = (c1[0] * scale, c1[1] * scale)
                add_node(
                    p2[0] * scale,
                    p2[1] * scale,
                    pin=(c2[0] * scale, c2[1] * scale),
                )
            cx, cy = x, y
            prev_cubic_out = None
        else:
            raise ValueError(f"unsupported path command {cmd}")
    return [(n["p"], n["in"], n["out"]) for n in nodes]


def extract_paths(svg: str) -> list[tuple[str, str]]:
    # Drop clip paths and other non-drawing definitions.
    svg = re.sub(r"<defs\b.*?</defs>", "", svg, flags=re.I | re.S)
    svg = re.sub(r"<clipPath\b.*?</clipPath>", "", svg, flags=re.I | re.S)
    paths = []
    for m in re.finditer(
        r'<path\b([^>]*)/?>', svg, flags=re.I
    ):
        attrs = m.group(1)
        d = re.search(r'\bd="([^"]+)"', attrs)
        fill = re.search(r'\bfill="([^"]+)"', attrs)
        if not d:
            continue
        fill_v = fill.group(1) if fill else "#000000"
        if fill_v in ("none", "transparent"):
            continue
        paths.append((d.group(1), fill_v))
    return paths


def encode_hvif(paths: list[tuple[str, str]], view: float = 256.0) -> bytes:
    scale = 64.0 / view
    styles = []
    parsed = []
    for d, fill in paths:
        styles.append(parse_color(fill))
        parsed.append(parse_path(d, scale))

    out = bytearray(b"ncif")
    out.append(len(styles))
    for r, g, b, a in styles:
        if a == 255:
            out += bytes([STYLE_SOLID_COLOR_NO_ALPHA, r, g, b])
        else:
            out += bytes([STYLE_SOLID_COLOR, r, g, b, a])

    out.append(len(parsed))
    for pts in parsed:
        if len(pts) > 255:
            raise ValueError("path has more than 255 points")
        flags = PATH_FLAG_CLOSED
        out.append(flags)
        out.append(len(pts))
        for point, pin, pout in pts:
            out += write_coord(point[0]) + write_coord(point[1])
            out += write_coord(pin[0]) + write_coord(pin[1])
            out += write_coord(pout[0]) + write_coord(pout[1])

    out.append(len(parsed))
    for i in range(len(parsed)):
        out += bytes([SHAPE_PATH_SOURCE, i, 1, i, 0])
    return bytes(out)


def to_rdef(hvif: bytes) -> str:
    h = hvif.hex().upper()
    lines = ['\t$"%s"' % h[i : i + 64] for i in range(0, len(h), 64)]
    return "resource vector_icon {\n" + "\n".join(lines) + "\n};\n"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("svg")
    ap.add_argument("-o", "--output", help="write rdef fragment here")
    ap.add_argument("--hvif", help="write raw HVIF bytes here")
    args = ap.parse_args()
    svg = Path(args.svg).read_text()
    view = 256.0
    m = re.search(r'viewBox="0 0 ([0-9.]+) ([0-9.]+)"', svg)
    if m:
        view = float(m.group(1))
    paths = extract_paths(svg)
    if not paths:
        print("no filled paths in SVG", file=sys.stderr)
        return 1
    hvif = encode_hvif(paths, view)
    if args.hvif:
        Path(args.hvif).write_bytes(hvif)
    rdef = to_rdef(hvif)
    if args.output:
        Path(args.output).write_text(rdef)
    else:
        sys.stdout.write(rdef)
    print(f"hvif {len(hvif)} bytes, {len(paths)} paths", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
