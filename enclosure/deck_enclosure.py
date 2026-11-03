"""FreeCAD model of the deck enclosure: a frame around the glass, a body that follows the board,
and a raised pocket on the back that the battery sits in, kapton-taped from the inside.

Headless:   /Applications/FreeCAD.app/Contents/Resources/bin/freecadcmd enclosure/deck_enclosure.py
In FreeCAD: open enclosure/deck_enclosure.FCStd, edit the Params spreadsheet, then run this file
            as a macro (Macro > Macros... > deck_enclosure.py). It rebuilds from the spreadsheet.
Either way it rewrites deck_enclosure.FCStd, deck_enclosure.step and stl/*.stl.

Frame used everywhere is the drawing's back view (right-handed, looking at the back):
  X to the right, so USB-C and the 3 side buttons are on the -X edge (the right edge when you
  face the screen), Y up (the terminal block edge is -Y), Z depth: 0 is the front of the glass,
  +Z goes towards the back.
Board numbers come from Waveshare's drawing (Esp32-s3-touch-lcd-4_3d.pdf); "measured" ones were
scaled off it and are good to about +-0.3 mm.
"""
import os
import sys

import FreeCAD as App
import MeshPart
import Part
from FreeCAD import Vector as V

HERE = os.path.dirname(os.path.abspath(__file__))
DOC_PATH = os.path.join(HERE, "deck_enclosure.FCStd")
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import pixelfont  # noqa: E402  the deck UI's own font, for the lettering

# name: (value, note). Lengths in mm. These seed the Params spreadsheet the first time.
DEFAULTS = {
    # board (drawing)
    "lens": (84.2, "cover glass, square"),
    "lens_r": (2.2, "glass corner radius"),
    "stack_z": (3.2, "glass front -> back of the LCD module and its FPC fold"),
    "pcb_back": (8.05, "glass front -> back face of the PCB"),
    "comp_z": (14.1, "tallest parts behind the PCB, except the terminal block (measured)"),
    "tb_z": (14.9, "top of the terminal block, the tallest part (measured)"),
    "pcb_x": (37.25, "PCB half width (74.5)"),
    "pcb_top": (39.35, "PCB top edge, y (measured)"),
    "pcb_bot": (-37.15, "PCB bottom edge, y (measured)"),
    "hole_x": (33.25, "M2.5 holes, +-x (66.5 apart)"),
    "hole_top": (35.3, "upper holes, y (measured)"),
    "hole_bot": (-33.2, "lower holes, y (measured)"),
    "standoff": (4.0, "M2.5 standoffs on the PCB back, height"),
    "standoff_d": (5.0, "standoff width (for the clash check)"),
    "btn_tip": (37.95, "side buttons reach this far towards -X (measured)"),
    "btn_z": (10.1, "side button centre depth (measured)"),
    "btn_y1": (29.2, "PWRKEY, the top side button (measured)"),
    "btn_y2": (22.0, "BOOT / RESET, closed off (measured)"),
    "btn_y3": (14.7, ""),
    "usb_y": (-10.6, "USB-C centre (measured)"),
    "usb_z": (9.7, ""),
    # frame around the glass
    "fit": (0.2, "glass to frame, per side"),
    "frame_wall": (2.0, "frame width around the glass"),
    "frame_r": (4.4, "frame corner radius"),
    "ledge": (1.0, "rim stands this far proud of the glass"),
    "frame_back": (4.6, "where the frame ends and the body starts (z)"),
    "shelf": (1.0, "flat step between frame and body"),
    # body
    "wall": (2.0, "body wall"),
    "back_wall": (1.6, "back plate"),
    "body_gap": (0.8, "PCB edge to body wall (button side gets the extra)"),
    "body_r": (5.0, "body corner radius"),
    "back_r": (2.5, "back edge fillet"),
    "taper": (4.3, "height of the frame-to-body slope"),
    # battery pocket (inside a raised block on the back)
    "bat_w": (50.0, "battery, across"),
    "bat_h": (60.0, "battery, up"),
    "bat_t": (8.0, "battery thickness"),
    "bat_y": (1.0, "battery centre, y"),
    "bat_clear": (0.3, "battery to pocket, per side"),
    "bat_gap": (0.5, "terminal block to battery"),
    "bat_top_clear": (0.8, "battery to pocket ceiling (0.2 printed too tight)"),
    "pocket_wall": (1.6, ""),
    "pocket_r": (2.5, "top edge fillet of the raised block"),
    "bay_x0": (4.0, "lead bay above the battery, towards the PH2.0 header"),
    "bay_x1": (24.0, ""),
    "bay_h": (4.0, "room for the leads to bend down to the header"),
    # screws, buttons, USB
    "screw_hole": (3.2, "loose, absorbs the +-0.3 on hole positions"),
    "head_d": (5.2, "screw head well"),
    "boss_r": (3.0, ""),
    "ring_r": (4.0, "raised ring around each screw"),
    "ring_h": (0.8, ""),
    "cap_hole": (4.3, ""),
    "cap_shaft": (4.0, ""),
    "cap_flange": (5.8, ""),
    "cap_flange_t": (0.8, ""),
    "cap_pocket": (1.2, "flange pocket depth inside the wall; 0.4 lets the cap float"),
    "cap_gap": (0.15, "nub tip to button when the cap is out"),
    "cap_proud": (0.8, "PWR cap face beyond the wall"),
    "usb_w": (9.6, "plug shell cut-out"),
    "usb_t": (3.8, ""),
    "usb_rw": (12.4, "recess around it, for fat overmolds"),
    "usb_rt": (6.6, ""),
    "usb_rd": (0.8, ""),
    "px": (0.7, "lettering pixel size"),
    "px_depth": (0.5, "lettering depth"),
}
TEXT = ""      # lettering on the battery block, off for now (was "AGENTS DECK")


# ---------- parameters ----------

def get_doc():
    for d in App.listDocuments().values():
        if d.FileName == DOC_PATH:
            return d
    if os.path.exists(DOC_PATH):
        return App.openDocument(DOC_PATH)
    d = App.newDocument("deck_enclosure")
    d.saveAs(DOC_PATH)
    return d


def params(doc):
    sheet = doc.getObject("Params")
    if sheet is None:
        sheet = doc.addObject("Spreadsheet::Sheet", "Params")
        sheet.set("A1", "name")
        sheet.set("B1", "value (mm)")
        sheet.set("C1", "note")
        for i, (k, (v, note)) in enumerate(DEFAULTS.items(), start=2):
            sheet.set(f"A{i}", k)
            sheet.set(f"B{i}", str(v))
            sheet.set(f"C{i}", note)
            sheet.setAlias(f"B{i}", k)
        doc.recompute()
    p = {}
    for k, (v, note) in DEFAULTS.items():
        try:
            p[k] = float(sheet.get(k))
        except Exception:     # a row added to DEFAULTS after the sheet was made: append it
            row = 2
            while sheet.getContents(f"A{row}"):
                row += 1
            sheet.set(f"A{row}", k)
            sheet.set(f"B{row}", str(v))
            sheet.set(f"C{row}", note)
            sheet.setAlias(f"B{row}", k)
            doc.recompute()
            p[k] = v
    return type("P", (), p)


# ---------- geometry helpers ----------

def rr_face(w, h, r, z=0.0, cx=0.0, cy=0.0):
    """Rounded rectangle face, centred on (cx, cy), at height z."""
    base = Part.makePlane(w - 2 * r, h - 2 * r, V(cx - w / 2 + r, cy - h / 2 + r, z))
    return base.makeOffset2D(r, 0)


def prism(face, z0, z1):
    f = face.copy()
    f.translate(V(0, 0, z0 - f.BoundBox.ZMin))
    return f.extrude(V(0, 0, z1 - z0))


def loft(f0, z0, f1, z1):
    w0, w1 = f0.OuterWire.copy(), f1.OuterWire.copy()
    w0.translate(V(0, 0, z0 - w0.BoundBox.ZMin))
    w1.translate(V(0, 0, z1 - w1.BoundBox.ZMin))
    return Part.makeLoft([w0, w1], True, True)


def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))


def cyl(r, p0, d, h):
    return Part.makeCylinder(r, h, V(*p0), V(*d))


def loop_edges(shape, z, min_span=0.0, max_span=1e9):
    """Horizontal edges lying at height z whose loop is between min_span and max_span wide."""
    out = []
    for e in shape.Edges:
        bb = e.BoundBox
        if abs(bb.ZMin - z) < 1e-4 and abs(bb.ZMax - z) < 1e-4:
            span = max(abs(bb.XMin), abs(bb.XMax), abs(bb.YMin - 1e-9), abs(bb.YMax))
            if min_span <= span <= max_span:
                out.append(e)
    return out


def fillet_at(shape, r, z, min_span=0.0, max_span=1e9):
    edges = loop_edges(shape, z, min_span, max_span)
    return shape.makeFillet(r, edges) if edges else shape


# ---------- parts ----------

def outlines(P):
    """Outer and inner rounded rectangles for the frame and the body."""
    fin = P.lens + 2 * P.fit                       # frame inner
    fout = fin + 2 * P.frame_wall                  # frame outer
    # The body's cavity follows the PCB plus body_gap; the button side gets 0.45 more so the
    # caps' nubs clear the actuators while the screen slides in.
    ix0, ix1 = -(P.pcb_x + P.body_gap + 0.45), P.pcb_x + P.body_gap + 0.45
    iy0, iy1 = P.pcb_bot - P.body_gap, P.pcb_top + P.body_gap
    icx, icy = (ix0 + ix1) / 2, (iy0 + iy1) / 2
    body_in = (ix1 - ix0, iy1 - iy0, P.body_r - P.wall, icx, icy)
    body_out = (ix1 - ix0 + 2 * P.wall, iy1 - iy0 + 2 * P.wall, P.body_r, icx, icy)
    return fin, fout, body_in, body_out


def shell(P):
    fin, fout, body_in, body_out = outlines(P)
    z_front = -P.ledge
    z_back_in = P.tb_z + P.bat_gap                 # also where the battery's inner face sits
    z_back = z_back_in + P.back_wall

    # Outside: frame, a 1 mm shelf, a slope down to the body, then the body.
    frame = prism(rr_face(fout, fout, P.frame_r), z_front, P.frame_back)
    shelf_in = fout - 2 * P.shelf
    slope_top = P.frame_back + P.taper - 1.0
    slope = loft(rr_face(shelf_in, shelf_in, P.frame_r - P.shelf), P.frame_back,
                 rr_face(*body_out[:3], cx=body_out[3], cy=body_out[4]), slope_top)
    body = prism(rr_face(*body_out[:3], cx=body_out[3], cy=body_out[4]), slope_top, z_back)
    outer = frame.multiFuse([slope, body]).removeSplitter()
    outer = fillet_at(outer, P.back_r, z_back)
    outer = fillet_at(outer, 2.0, slope_top)                       # slope into the body, concave
    outer = fillet_at(outer, 0.6, P.frame_back, min_span=fout / 2 - 0.01)  # frame's back edge
    outer = fillet_at(outer, 0.6, z_front, min_span=fout / 2 - 0.01)       # front edge

    # Inside: room for the glass and LCD, a 41-deg slope (prints without supports), the body.
    z_slope = P.stack_z + 0.2
    cav = prism(rr_face(fin, fin, P.lens_r + P.fit), z_front - 1, z_slope)
    cav_slope = loft(rr_face(fin, fin, P.lens_r + P.fit), z_slope,
                     rr_face(*body_in[:3], cx=body_in[3], cy=body_in[4]), z_slope + P.taper)
    cav_body = prism(rr_face(*body_in[:3], cx=body_in[3], cy=body_in[4]), z_slope + P.taper, z_back_in)
    lead_in = loft(rr_face(fin + 1.0, fin + 1.0, P.lens_r + P.fit + 0.5), z_front - 0.001,
                   rr_face(fin, fin, P.lens_r + P.fit), z_front + 0.5)
    s = outer.cut(cav.multiFuse([cav_slope, cav_body, lead_in]))

    # Screw bosses inside, landing on the board's standoffs; raised rings outside (like the
    # screws on a memory card).
    adds = []
    z_boss = P.pcb_back + P.standoff
    for x in (-P.hole_x, P.hole_x):
        for y in (P.hole_top, P.hole_bot):
            adds.append(cyl(P.boss_r, (x, y, z_boss), (0, 0, 1), z_back_in - z_boss + 0.2))
            ring = cyl(P.ring_r, (x, y, z_back - 0.5), (0, 0, 1), P.ring_h + 0.5)
            adds.append(fillet_at(ring, 0.4, z_back + P.ring_h))

    # Battery: a raised block on the back, hollow inside. The battery goes in from the front
    # before the screen and is kapton-taped into the pocket. A bay above it, towards the PH2.0
    # header (top right, seen from the back), leaves room for the leads to bend down.
    inner, outer, z_ceiling, z_top = pocket(P)
    block = fillet_at(prism(outer, z_back - 0.5, z_top), P.pocket_r, z_top)
    adds.append(block)

    # Grip ribs across the bottom of the back, like the PS1 memory card.
    rib_y0 = P.bat_y - (P.bat_h / 2 + P.bat_clear) - P.pocket_wall - 2.0
    for i in range(3):
        y = rib_y0 - 1.8 * i
        adds.append(cyl(0.7, (-20, y, z_back), (1, 0, 0), 40))
    s = s.multiFuse(adds).removeSplitter()

    cuts = []
    for x in (-P.hole_x, P.hole_x):
        for y in (P.hole_top, P.hole_bot):
            cuts.append(cyl(P.screw_hole / 2, (x, y, P.pcb_back - 1), (0, 0, 1), 20))
            cuts.append(cyl(P.head_d / 2, (x, y, z_back + P.ring_h - 2.0), (0, 0, 1), 5))
    cuts.append(prism(inner, z_back_in - 1, z_ceiling))

    # PWRKEY only (BOOT and RESET stay closed): a hole through the wall and a pocket on the
    # inside for the cap's flange.
    wall_in = body_in[3] - body_in[0] / 2           # x of the inner face on the button side
    cuts.append(cyl(P.cap_hole / 2, (wall_in + 1, P.btn_y1, P.btn_z), (-1, 0, 0), 10))
    cuts.append(cyl(P.cap_flange / 2 + 0.2, (wall_in + 1, P.btn_y1, P.btn_z), (-1, 0, 0), 1 + P.cap_pocket))

    # USB-C: a slot for the plug shell inside a shallow recess.
    def stadium_x(w, t, x0, x1):
        f = rr_face(t, w, t / 2 - 0.01)                   # in XY: x = depth (z), y = along the edge
        solid = f.extrude(V(0, 0, x1 - x0))
        solid.rotate(V(0, 0, 0), V(0, 1, 0), 90)          # extrusion axis Z -> X, face x -> -Z
        solid.translate(V(x0, P.usb_y, P.usb_z))
        return solid
    wall_out = wall_in - P.wall
    cuts.append(stadium_x(P.usb_w, P.usb_t, wall_out - 5, wall_in + 1))
    cuts.append(stadium_x(P.usb_rw, P.usb_rt, wall_out - 5, wall_out + P.usb_rd))

    # Pixel lettering on top of the battery block, in the deck UI's own font.
    if TEXT:
        cuts.append(lettering(P, TEXT, P.bat_y, z_top))
    return s.cut(cuts[0].multiFuse(cuts[1:]))


def pocket(P):
    """Battery pocket outline (inner), the raised block's outline (outer), and their heights."""
    bw, bh = P.bat_w + 2 * P.bat_clear, P.bat_h + 2 * P.bat_clear
    top = P.bat_y + bh / 2
    bay = rr_face(P.bay_x1 - P.bay_x0, P.bay_h + 2, 0.8, cx=(P.bay_x0 + P.bay_x1) / 2, cy=top + P.bay_h / 2 - 1)
    inner = rr_face(bw, bh, 0.8, cy=P.bat_y).fuse(bay).removeSplitter().Faces[0]
    inner = inner.makeOffset2D(1.0, 0).makeOffset2D(-1.0, 0)          # round the inside corners
    outer = inner.makeOffset2D(P.pocket_wall, 0).makeOffset2D(1.5, 0).makeOffset2D(-1.5, 0)
    z_ceiling = P.tb_z + P.bat_gap + P.bat_t + P.bat_top_clear
    return inner, outer, z_ceiling, z_ceiling + P.pocket_wall


def lettering(P, text, cy, z):
    font = pixelfont.BIG
    glyphs = [pixelfont.parse(font["glyphs"][c]) for c in text]
    width = sum(w + 1 for _, w, _ in glyphs) - 1
    x = -width * P.px / 2
    top = cy + font["cap"] * P.px / 2
    boxes = []
    for top_row, w, rows in glyphs:
        for r, row in enumerate(rows):
            y1 = top - (top_row + r) * P.px
            c = 0
            while c < w:                                    # one box per horizontal run
                if row[c] == "#":
                    c0 = c
                    while c < w and row[c] == "#":
                        c += 1
                    boxes.append(box(x + c0 * P.px, x + c * P.px, y1 - P.px, y1, z - P.px_depth, z + 1))
                else:
                    c += 1
        x += (w + 1) * P.px
    return boxes[0].multiFuse(boxes[1:]).removeSplitter()


def cap(P, proud):
    """Floating button cap, axis on +Z, face at z=0. `proud` < 0 sits below the wall."""
    _, _, body_in, _ = outlines(P)
    wall_in = -(body_in[3] - body_in[0] / 2)        # unsigned x of the inner wall face
    lip = P.wall - P.cap_pocket
    shaft = lip + proud
    flange_out = wall_in + P.cap_pocket - P.cap_flange_t   # flange inner face, cap all the way out
    nub = flange_out - (P.btn_tip + P.cap_gap)
    parts = [
        Part.makeCylinder(P.cap_shaft / 2, shaft),
        Part.makeCylinder(P.cap_flange / 2, P.cap_flange_t, V(0, 0, shaft)),
        Part.makeCylinder(1.0, nub, V(0, 0, shaft + P.cap_flange_t)),
    ]
    c = parts[0].multiFuse(parts[1:]).removeSplitter()
    c = fillet_at(c, 0.3, shaft + P.cap_flange_t + nub)    # chamfer-ish tip: pushes the cap out
    return fillet_at(c, 0.4, 0.0)


def ghosts(P):
    """Rough board and battery, for clash checks and for looking at in FreeCAD."""
    board = [
        prism(rr_face(P.lens, P.lens, P.lens_r), 0, 0.7),
        box(-37.65, 37.65, -36.3, 40.4, 0.7, P.stack_z),
        box(-P.pcb_x, P.pcb_x, P.pcb_bot, P.pcb_top, P.pcb_back - 1.6, P.pcb_back),
        box(-36.65, -29.3, P.usb_y - 4.5, P.usb_y + 4.5, P.pcb_back, P.pcb_back + 3.3),
        box(-18.1, 17.7, -25.7, -16.6, P.pcb_back, P.tb_z),
    ]
    comps = box(-P.pcb_x + 1, P.pcb_x - 1, P.pcb_bot + 1, P.pcb_top - 1, P.pcb_back, P.comp_z)
    for x in (-P.hole_x, P.hole_x):
        for y in (P.hole_top, P.hole_bot):
            comps = comps.cut(cyl(P.boss_r + 0.1, (x, y, 0), (0, 0, 1), 30))
            board.append(cyl(P.standoff_d / 2, (x, y, P.pcb_back), (0, 0, 1), P.standoff))
    board.append(comps)
    for y in (P.btn_y1, P.btn_y2, P.btn_y3):
        board.append(box(-P.btn_tip, -34.0, y - 1.1, y + 1.1, P.btn_z - 1.1, P.btn_z + 1.1))
    z_bat = P.tb_z + P.bat_gap
    battery = box(-P.bat_w / 2, P.bat_w / 2, P.bat_y - P.bat_h / 2, P.bat_y + P.bat_h / 2, z_bat, z_bat + P.bat_t)
    return board[0].multiFuse(board[1:]), battery


# ---------- build ----------

def put(doc, name, shape, group=None):
    obj = doc.getObject(name) or doc.addObject("Part::Feature", name)
    obj.Shape = shape
    if group is not None and obj not in group.Group:
        group.addObject(obj)
    return obj


def export_stl(shape, path):
    mesh = MeshPart.meshFromShape(Shape=shape, LinearDeflection=0.02, AngularDeflection=0.08, Relative=False)
    mesh.write(path)


def main():
    doc = get_doc()
    P = params(doc)
    sh, pwr = shell(P), cap(P, P.cap_proud)
    board, battery = ghosts(P)
    for name, s in (("Shell", sh), ("Cap_PWR", pwr)):
        assert s.isValid(), name

    ref = doc.getObject("Reference") or doc.addObject("App::DocumentObjectGroup", "Reference")
    put(doc, "Shell", sh)
    # Cap shown in place, face outwards on the -X wall.
    _, _, body_in, _ = outlines(P)
    placed = pwr.copy()
    placed.rotate(V(0, 0, 0), V(0, 1, 0), 90)                # axis +Z -> +X (face towards -X)
    placed.translate(V(body_in[3] - body_in[0] / 2 - P.wall - P.cap_proud, P.btn_y1, P.btn_z))
    put(doc, "Cap_PWR", placed)
    put(doc, "Board", board, ref)
    put(doc, "Battery", battery, ref)
    if App.GuiUp:
        import FreeCADGui as Gui
        colours = {"Shell": ((0.75, 0.85, 0.9), 55), "Board": ((0.2, 0.45, 0.3), 0),
                   "Battery": ((0.85, 0.75, 0.3), 0)}
        for name, (col, transp) in colours.items():
            vo = Gui.ActiveDocument.getObject(name)
            vo.ShapeColor, vo.Transparency = col, transp
    doc.recompute()
    doc.save()

    out = os.path.join(HERE, "stl")
    os.makedirs(out, exist_ok=True)
    # Shell prints front-down (rim on the bed) so the back's details face up.
    flat = sh.copy()
    flat.translate(V(0, 0, -flat.BoundBox.ZMin))
    export_stl(flat, os.path.join(out, "shell.stl"))
    export_stl(pwr, os.path.join(out, "cap_pwr.stl"))
    Part.export([doc.getObject(n) for n in ("Shell", "Cap_PWR")], os.path.join(HERE, "deck_enclosure.step"))

    bb = sh.optimalBoundingBox()
    z_back = P.tb_z + P.bat_gap + P.back_wall
    print(f"shell {bb.XLength:.1f} x {bb.YLength:.1f} x {bb.ZLength:.1f} mm, body {z_back + P.ledge:.1f} mm deep")
    grip = z_back + P.ring_h - 2.0 - (P.pcb_back + P.standoff)
    print(f"screws: head seat to standoff tip {grip:.2f} mm, so M2.5 x 6 goes {6 - grip:.2f} mm into the standoff")
    print(f"clash board {sh.common(board).Volume:.3f} mm3, battery {sh.common(battery).Volume:.3f} mm3, "
          f"cap {sh.common(placed).Volume:.3f} mm3, cap to button {placed.distToShape(board)[0]:.2f} mm")
    print(f"battery to board {battery.distToShape(board)[0]:.2f} mm")


main()
