"""Contact sheet of the enclosure with the board and battery seen through the clear plastic.

Run after deck_enclosure.py:
  /Applications/FreeCAD.app/Contents/Resources/bin/freecadcmd enclosure/render_preview.py
Writes enclosure/preview.png. A small z-buffer renderer; the shell is composited as one
translucent layer over whatever is behind it, which is close enough to judge the look.
"""
import math
import os

import FreeCAD as App
import numpy as np
import Part
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SIZE = 520
CLEAR = (np.array([0.80, 0.88, 0.95]), 0.45)   # frosted clear PETG: tint, opacity
LIGHT = np.array([0.35, 0.55, 0.76]) / np.linalg.norm([0.35, 0.55, 0.76])


def tris(shape, tol=0.15):
    pts, faces = shape.tessellate(tol)
    p = np.array([[v.x, v.y, v.z] for v in pts])
    return p[np.array(faces)]


def raster(t, R, col, span):
    """Z-buffer one mesh. R rows: screen x, screen y, towards the camera. Returns (rgb, z)."""
    rgb = np.ones((SIZE, SIZE, 3))
    zb = np.full((SIZE, SIZE), -1e9)
    t = t @ R.T
    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    ln = np.linalg.norm(n, axis=1)
    ok = ln > 1e-12
    t, n = t[ok], n[ok] / ln[ok, None]
    sh = 0.35 + 0.65 * np.abs(n @ LIGHT)        # two-sided, so sections show their insides
    s = SIZE / span
    P = np.empty_like(t)
    P[..., 0] = t[..., 0] * s + SIZE / 2
    P[..., 1] = SIZE / 2 - t[..., 1] * s
    P[..., 2] = t[..., 2]
    for k in range(len(P)):
        p = P[k]
        x0, y0 = np.maximum(np.floor(p[:, :2].min(0)).astype(int), 0)
        x1, y1 = np.minimum(np.ceil(p[:, :2].max(0)).astype(int), SIZE - 1)
        if x1 < x0 or y1 < y0:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        (ax, ay, az), (bx, by, bz), (cx, cy, cz) = p
        d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(d) < 1e-12:
            continue
        w0 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / d
        w1 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / d
        w2 = 1 - w0 - w1
        inside = (w0 >= -1e-6) & (w1 >= -1e-6) & (w2 >= -1e-6)
        z = w0 * az + w1 * bz + w2 * cz
        sub = zb[y0:y1 + 1, x0:x1 + 1]
        upd = inside & (z > sub)
        sub[upd] = z[upd]
        rgb[y0:y1 + 1, x0:x1 + 1][upd] = col * sh[k]
    return rgb, zb


def view(shell_t, solid_parts, R, span, label):
    """Opaque parts, then the shell as one translucent layer in front of them."""
    rgb, zb = np.ones((SIZE, SIZE, 3)), np.full((SIZE, SIZE), -1e9)
    for t, col in solid_parts:
        c, z = raster(t, R, np.array(col), span)
        upd = z > zb
        rgb[upd], zb[upd] = c[upd], z[upd]
    tint, a = CLEAR
    c, z = raster(shell_t, R, tint, span)
    front = z > zb
    alone = front & (zb < -1e8)
    rgb[front] = c[front] * a + rgb[front] * (1 - a)
    rgb[alone] = c[alone] * 0.9 + 0.1          # shell over empty background: keep it visible
    im = Image.fromarray((np.clip(rgb, 0, 1) * 255).astype(np.uint8))
    ImageDraw.Draw(im).text((8, 8), label, fill=(0, 0, 0))
    return im


def rot(ax, a):
    c, s = math.cos(a), math.sin(a)
    if ax == "x":
        return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])
    return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])


def main():
    doc = App.openDocument(os.path.join(HERE, "deck_enclosure.FCStd"))
    shape = {o.Name: o.Shape for o in doc.Objects if hasattr(o, "Shape") and not o.Shape.isNull()}
    shell = tris(shape["Shell"])
    caps = [(tris(shape["Cap_PWR"]), (0.25, 0.25, 0.28))]
    board = (tris(shape["Board"]), (0.18, 0.42, 0.28))
    battery = (tris(shape["Battery"]), (0.78, 0.72, 0.45))
    half = Part.makeBox(200, 200, 200, App.Vector(-200, -100, -100))   # drops x < 0: cut at x=0
    sec = tris(shape["Shell"].cut(half))
    sec_parts = [(tris(shape["Board"].cut(half)), board[1]), (tris(shape["Battery"].cut(half)), battery[1])]

    back = np.eye(3)                                     # looking at the back, X right
    front = np.array([[-1, 0, 0], [0, 1, 0], [0, 0, -1]])
    side = np.array([[0, 0, 1], [0, 1, 0], [-1, 0, 0]])  # from the USB side, back to the right
    iso_b = rot("x", 0.45) @ rot("y", 0.65) @ back
    iso_f = rot("x", 0.35) @ rot("y", -0.6) @ front
    views = [
        view(shell, [board] + caps, front, 105, "front"),
        view(shell, [board, battery] + caps, back, 105, "back"),
        view(shell, [board, battery] + caps, iso_b, 120, "back, battery in"),
        view(shell, [board] + caps, iso_b, 120, "back, no battery (the pocket)"),
        view(shell, caps, iso_f, 120, "front, empty"),
        view(shell, [board, battery] + caps, side, 105, "USB / button side"),
        view(sec, sec_parts, side, 105, "section x=0"),
        view(shell, [board] + caps, rot("x", 0.3) @ rot("y", -0.55) @ side, 110, "buttons and USB-C"),
    ]
    sheet = Image.new("RGB", (SIZE * 4, SIZE * 2), "white")
    for i, im in enumerate(views):
        sheet.paste(im, ((i % 4) * SIZE, (i // 4) * SIZE))
    sheet.save(os.path.join(HERE, "preview.png"))
    print("wrote preview.png")


main()
