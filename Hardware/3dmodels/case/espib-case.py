"""Printable case for the ESPIB assembly. Run as a FreeCAD macro.

Writes espib-case.FCStd and one STL per part, already turned for printing.
Uses the coordinates of ../espib-assembly.FCStd:
  x across the board, y along it (-y = USB end), z up (GPIB connector points to -z)

tray    instrument side. Its floor replaces the printed washers: the M3x5 screws
        go through floor and connector flange into the standoffs.
lid     snaps onto the tray.
window  optional light window for clear filament, pushed into the lid from inside.
"""
import os
import FreeCAD, Part, Mesh, MeshPart
from FreeCAD import Vector as V

HERE = globals().get('CASE_DIR') or os.path.dirname(os.path.abspath(__file__))

# ---- dimensions (mm) ---------------------------------------------------------
WALL = 2.0            # tray and lid side walls
WALL_USB = 1.8        # wall around the USB plugs
TOP = 1.4             # lid top
FLOOR = 1.8           # takes the place of the 1.8 mm washers
FLOOR_TOP = -6.05     # front face of the connector flange, at the screw holes
IN_X = 15.0           # inside half width
IN_USB = -35.45       # inside, blank end of the PCB
IN_USB_UP = -28.3     # inside, above the PCB next to the USB sockets
IN_ANT = 37.0         # inside, antenna end
IN_TOP = 17.8         # inside, top
FOOT_X = 9.5          # half width of the flat floor, 45 deg slopes start here
FOOT_USB, FOOT_ANT = -30.2, 30.2
SPLIT = 1.2           # parting line
TONGUE_H, TONGUE_T, LAP = 2.4, 0.9, 0.15
SNAP, SNAP_LEN = 0.45, 20.0
HOLE_Y, HOLE_D = 23.4, 3.4
SHELL_GAP = 0.4       # around the GPIB connector shell
USB_X, USB_Z = (-5.85, 5.65), 15.8
PLUG_W, PLUG_H, PLUG_GAP = 11.0, 6.4, 0.4
WIN = (-9.0, 9.0, -17.0, 7.0)   # light window x0, x1, y0, y1
WIN_RIM, WIN_RIM_T, WIN_GAP = 1.2, 0.8, 0.1
VENTS = 5
D = 1.6 * 2 ** 0.5     # vertical thickness of a 1.6 mm wall at 45 deg

OX, OU, OA = IN_X + WALL, IN_USB - WALL, IN_ANT + WALL
OUP, OT, OB = IN_USB_UP - WALL_USB, IN_TOP + TOP, FLOOR_TOP - FLOOR
Z_SLOPE = 4.8         # where the slope above the blank PCB end starts

# ---- helpers -----------------------------------------------------------------
def prism(points, direction):
    return Part.Face(Part.makePolygon(points + points[:1])).extrude(direction)

def along_y(pts):     # profile in x,z
    return prism([V(x, -60, z) for x, z in pts], V(0, 120, 0))

def along_x(pts):     # profile in y,z
    return prism([V(-40, y, z) for y, z in pts], V(80, 0, 0))

def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))

def plan(off, z0, z1, r):
    b = box(-IN_X - off, IN_X + off, IN_USB - off, IN_ANT + off, z0, z1)
    return b.makeFillet(r, [e for e in b.Edges if abs(e.BoundBox.ZLength - (z1 - z0)) < 1e-6]) if r else b

# ---- outer and inner volume --------------------------------------------------
c = 0.8
outer = along_y([(-FOOT_X, OB), (FOOT_X, OB), (OX, OB + OX - FOOT_X), (OX, OT - c), (OX - c, OT),
                 (c - OX, OT), (-OX, OT - c), (-OX, OB + OX - FOOT_X)])
outer = outer.common(along_x([(FOOT_USB, OB), (FOOT_ANT, OB), (OA, OB + OA - FOOT_ANT), (OA, OT - c), (OA - c, OT),
                              (OUP + c, OT), (OUP, OT - c), (OUP, Z_SLOPE + OUP - OU), (OU, Z_SLOPE), (OU, OB + FOOT_USB - OU)]))
outer = outer.common(plan(WALL, -30, 40, 2.5))

def slope(x, foot):   # inner surface of the 45 deg walls
    return OB + D + (x - foot)
fx = FOOT_X + FLOOR - D
inner = along_y([(-fx, FLOOR_TOP), (fx, FLOOR_TOP), (IN_X, slope(IN_X, FOOT_X)), (IN_X, IN_TOP),
                 (-IN_X, IN_TOP), (-IN_X, slope(IN_X, FOOT_X))])
fu, fa = FOOT_USB - FLOOR + D, FOOT_ANT + FLOOR - D
inner = inner.common(along_x([(fu, FLOOR_TOP), (fa, FLOOR_TOP), (IN_ANT, slope(IN_ANT, FOOT_ANT)), (IN_ANT, IN_TOP),
                              (IN_USB_UP, IN_TOP), (IN_USB_UP, Z_SLOPE - D + IN_USB_UP - OU),
                              (IN_USB, Z_SLOPE - D + IN_USB - OU), (IN_USB, slope(-IN_USB, -FOOT_USB))]))

def ridge(x, h):      # triangular snap ridge at the middle of both long sides
    z = SPLIT + TONGUE_H / 2
    out = [prism([V(s * (x - .3), -SNAP_LEN / 2, z - h - .3), V(s * (x + h), -SNAP_LEN / 2, z), V(s * (x - .3), -SNAP_LEN / 2, z + h + .3)],
                 V(0, SNAP_LEN, 0)) for s in (-1, 1)]
    return out[0].fuse(out[1])

# ---- tray --------------------------------------------------------------------
tray = outer.common(box(-50, 50, -60, 60, -30, SPLIT))
tray = tray.fuse(plan(TONGUE_T, SPLIT - 1, SPLIT + TONGUE_H, 1.5)).fuse(ridge(IN_X + TONGUE_T, SNAP))
# the tongue root must not stick out of the outer shape or fill the inside
tray = tray.cut(inner)
asm_file = os.path.normpath(os.path.join(HERE, '..', 'espib-assembly.FCStd'))
is_open = [d for d in FreeCAD.listDocuments().values() if d.FileName == asm_file]
asm = is_open[0] if is_open else FreeCAD.openDocument(asm_file, True)
conn = asm.GPIB_Connector.Shape.copy(); conn.Placement = asm.GPIB_Connector.Placement
shell = max(conn.slice(V(0, 0, 1), FLOOR_TOP - FLOOR / 2), key=lambda w: w.BoundBox.DiagonalLength)
hole = Part.Face(shell).makeOffset2D(SHELL_GAP)
if not is_open: FreeCAD.closeDocument(asm.Name)
hole.translate(V(0, 0, OB - 1 - hole.BoundBox.ZMin))
tray = tray.cut(hole.extrude(V(0, 0, FLOOR + 2)))
for s in (-1, 1):
    tray = tray.cut(Part.makeCylinder(HOLE_D / 2, FLOOR + 2, V(0, s * HOLE_Y, OB - 1)))
tray = tray.removeSplitter()

# ---- lid ---------------------------------------------------------------------
lid = outer.common(box(-50, 50, -60, 60, SPLIT, 40)).cut(inner)
lid = lid.cut(plan(TONGUE_T + LAP, SPLIT - 1, SPLIT + TONGUE_H + 0.2, 1.5 + LAP)).cut(ridge(IN_X + TONGUE_T + LAP, SNAP))
g = PLUG_GAP
lid = lid.cut(box(USB_X[0] - PLUG_W / 2 - g, USB_X[1] + PLUG_W / 2 + g, -60, IN_USB_UP + 0.8, USB_Z - PLUG_H / 2 - g, 40))
lid = lid.cut(box(-6, 6, OA - 1.0, OA + 1, SPLIT - 1, SPLIT + 1.0))            # opening notch
lid = lid.cut(box(WIN[0], WIN[1], WIN[2], WIN[3], IN_TOP - 1, OT + 1))
for i in range(VENTS):
    y = 13.5 + 3.4 * i
    lid = lid.cut(box(-8, 8, y, y + 1.6, IN_TOP - 1, OT + 1))
lid = lid.removeSplitter()

# ---- light window ------------------------------------------------------------
w, r = WIN_GAP, WIN_RIM
window = box(WIN[0] + w, WIN[1] - w, WIN[2] + w, WIN[3] - w, IN_TOP, OT)
window = window.fuse(box(WIN[0] - r, WIN[1] + r, WIN[2] - r, WIN[3] + r, IN_TOP - WIN_RIM_T, IN_TOP)).removeSplitter()

# ---- output ------------------------------------------------------------------
for n in list(FreeCAD.listDocuments()):
    if FreeCAD.getDocument(n).Label == 'espib-case': FreeCAD.closeDocument(n)
doc = FreeCAD.newDocument('espib_case'); doc.Label = 'espib-case'
for name, shape, colour, flip in (('Tray', tray, (.22, .24, .27), False), ('Lid', lid, (.22, .24, .27), True),
                                  ('Window', window, (.85, .92, .95), False)):
    o = doc.addObject('Part::Feature', name); o.Shape = shape
    if FreeCAD.GuiUp:
        o.ViewObject.ShapeColor = colour
        if name == 'Window': o.ViewObject.Transparency = 60
    s = shape.copy()
    if flip: s.rotate(V(), V(1, 0, 0), 180)
    s.translate(V(0, 0, -s.BoundBox.ZMin))
    m = MeshPart.meshFromShape(Shape=s, LinearDeflection=0.03, AngularDeflection=0.2)
    m.write(os.path.join(HERE, 'espib-case-%s.stl' % name.lower()))
    print(name, 'valid', shape.isValid(), 'solids', len(shape.Solids), 'volume %.1f cm3' % (shape.Volume / 1000),
          'mesh closed', m.isSolid(), [round(v, 1) for v in (shape.BoundBox.XLength, shape.BoundBox.YLength, shape.BoundBox.ZLength)])
doc.recompute()
doc.saveAs(os.path.join(HERE, 'espib-case.FCStd'))
