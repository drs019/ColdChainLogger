#!/usr/bin/python3
"""Carrier board for the cold-chain logger, revision C: placement, fit check, routing, KiCad board file, design-rule check.
Run with the Python that has KiCad's pcbnew module (KiCad 7), for example: /usr/bin/python3 design_board.py
It needs KiCad's own footprint library. If it is not found, set KICAD7_FOOTPRINT_DIR to its folder.
The board is a design only: it has not been manufactured or tested.

What changed from revision B:
 - The 5 V terminal J3 is turned by 180 degrees, so its wires enter from the edge of the board. In revision B they had to come
   from the side of the microSD module.

What changed from revision A:
 - The 5 V terminal has moved, so its body is clear of the mounting hole and the screw head.
 - The microSD, buzzer and clock modules have areas of the usual size for such modules: check them against the real ones. The microSD and buzzer modules are joined to J5 and J4
   by the short leads they already have, so the order of their pins does not matter: each lead goes to the pin of the same name.
 - The antenna end of the ESP32 board is beyond the board edge, over a cut-out.
 - Every part has its real outline from KiCad's library, so the design-rule check also finds parts that do not fit."""
import csv, heapq, itertools, json, math, os, sys
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I

G = 1.27                         # routing grid, mm. Every pad sits on this grid.
BOARD_W, BOARD_H = 100.0, 70.0
OUT = os.path.dirname(os.path.abspath(__file__))
def mm(g): return round(g * G, 4)

LIB = next((d for d in (os.environ.get('KICAD7_FOOTPRINT_DIR', ''), '/usr/share/kicad/footprints', r'C:\Program Files\KiCad\7.0\share\kicad\footprints',
                        '/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints') if d and os.path.isdir(d)), None)
if LIB is None: raise SystemExit("KiCad's footprint library was not found. Set KICAD7_FOOTPRINT_DIR to its folder.")

# ---------------- parts: footprint, turn in degrees, and (pin name, net, gx, gy) for each pin in the order of the footprint ----------------
ROW_A = ['VIN', 'GND', 'D13', 'D12', 'D14', 'D27', 'D26', 'D25', 'D33', 'D32', 'D35', 'D34', 'VN', 'VP', 'EN']
ROW_B = ['3V3', 'GND', 'D15', 'D2', 'D4', 'RX2', 'TX2', 'D5', 'D18', 'D19', 'D21', 'RX0', 'TX0', 'D22', 'D23']
ESP_NET = {'VIN': '5V', 'GND': 'GND', '3V3': '3V3', 'D4': 'DAT', 'D5': 'SD_CS', 'D18': 'SD_SCK', 'D19': 'SD_MISO', 'D23': 'SD_MOSI',
           'D21': 'SDA', 'D22': 'SCL', 'D27': 'BUZ'}
SOCKET = ('Connector_PinSocket_2.54mm', 'PinSocket_1x15_P2.54mm_Vertical')
EX, EY1, EY2 = 49, 14, 34                                             # ESP32 board: first pin and the two rows (25.4 mm apart)
PARTS = {
 'J1': dict(value='ESP32 board, row A (socket 1x15)', fp=SOCKET, turn=90, pads=[(n, ESP_NET.get(n, ''), EX + 2 * i, EY1) for i, n in enumerate(ROW_A)]),
 'J2': dict(value='ESP32 board, row B (socket 1x15)', fp=SOCKET, turn=90, pads=[(n, ESP_NET.get(n, ''), EX + 2 * i, EY2) for i, n in enumerate(ROW_B)]),
 'J3': dict(value='5 V in (screw terminal)', fp=('TerminalBlock', 'TerminalBlock_bornier-2_P5.08mm'), turn=180, pads=[('5V', '5V', 14, 6), ('GND', 'GND', 10, 6)]),
 'J4': dict(value='Lead to the buzzer module (header 1x3)', fp=('Connector_PinHeader_2.54mm', 'PinHeader_1x03_P2.54mm_Vertical'), turn=0,
            pads=[('VCC', '3V3', 26, 4), ('I/O', 'BUZ', 26, 6), ('GND', 'GND', 26, 8)]),
 'J5': dict(value='Lead to the microSD module (header 1x6)', fp=('Connector_PinHeader_2.54mm', 'PinHeader_1x06_P2.54mm_Vertical'), turn=90,
            pads=[('GND', 'GND', 24, 37), ('VCC', '5V', 26, 37), ('MISO', 'SD_MISO', 28, 37), ('MOSI', 'SD_MOSI', 30, 37), ('SCK', 'SD_SCK', 32, 37), ('CS', 'SD_CS', 34, 37)]),
 'J6': dict(value='DS3231 module (header 1x5)', fp=('Connector_PinHeader_2.54mm', 'PinHeader_1x05_P2.54mm_Vertical'), turn=0,
            pads=[('3V3', '3V3', 52, 42), ('SDA', 'SDA', 52, 44), ('SCL', 'SCL', 52, 46), ('NC', '', 52, 48), ('GND', 'GND', 52, 50)]),
 'J7': dict(value='DS18B20 probe (screw terminal)', fp=('TerminalBlock', 'TerminalBlock_bornier-3_P5.08mm'), turn=0,
            pads=[('DAT', 'DAT', 10, 50), ('VCC', '3V3', 14, 50), ('GND', 'GND', 18, 50)]),
 'R1': dict(value='4.7k pull-up', fp=('Resistor_THT', 'R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal'), turn=0, pads=[('1', 'DAT', 10, 43), ('2', '3V3', 18, 43)]),
 'C1': dict(value='100 uF, 10 V', fp=('Capacitor_THT', 'CP_Radial_D6.3mm_P2.50mm'), turn=0, pads=[('+', '5V', 18, 6), ('-', 'GND', 20, 6)]),
}
HOLES = [(4.0, 4.0), (96.0, 4.0), (4.0, 66.0), (96.0, 66.0)]        # M3 mounting holes, mm
SCREW_R = 3.0                                                        # radius of an M3 pan-head screw, mm
# Modules that lie on or above the board: x0, y0, x1, y1 mm. ESP32 board: 9.7 mm before the first pin, 6.2 mm after the last, 28.3 mm wide.
ESP32 = (mm(EX) - 9.7, mm((EY1 + EY2) / 2) - 14.15, mm(EX + 28) + 6.2, mm((EY1 + EY2) / 2) + 14.15)
MODULES = {'microSD module, 42 x 24 mm': (2.5, 18.0, 44.5, 42.0), 'buzzer module, 33 x 13 mm': (36.0, 2.0, 69.0, 15.0),
           'DS3231 module, 18 x 14.5 mm, either side of J6': (mm(52) - 18.0, 51.17, mm(52) + 18.0, 65.67)}
NOTCH = (96.0, 20.5, BOARD_W, 40.5)                                  # cut out of the right edge, under the antenna
ANTENNA = (ESP32[2] - 6.5, mm(24) - 9.0, ESP32[2], mm(24) + 9.0)     # the last 6.5 mm of the ESP32 module, 18 mm wide
QUIET = (84.0, 19.3, BOARD_W, 41.7)                                  # no tracks here, between the rows near the antenna
LABELS = (29.0, 48.0, 44.5, 52.6)                                    # the pin names of J5: no vias through them
BLOCK_R = {'TerminalBlock': 2.2}                                     # how near another net's track may come to a pad's centre, mm
WIDTH = {'5V': 1.0, 'GND': 1.0, '3V3': 0.8}; SIGNAL_W = 0.5; VIA_D, VIA_DRILL = 1.0, 0.5
NETS = ['5V', 'GND', '3V3', 'DAT', 'SD_CS', 'SD_SCK', 'SD_MISO', 'SD_MOSI', 'SDA', 'SCL', 'BUZ']
ROUTE_ORDER = ['BUZ', 'DAT', 'SD_CS', 'SD_SCK', 'SD_MISO', 'SDA', 'SCL', 'SD_MOSI', '3V3', '5V', 'GND']

# ---------------- footprints from the library, and the fit check ----------------
def footprint(ref):
    p = PARTS[ref]; fp = pcbnew.FootprintLoad(os.path.join(LIB, p['fp'][0] + '.pretty'), p['fp'][1])
    if fp is None: raise SystemExit(f'footprint {p["fp"]} is not in the library')
    fp.SetFPID(pcbnew.LIB_ID(*p['fp'])); fp.SetReference(ref); fp.SetValue(p['value'])
    fp.SetPosition(VECTOR2I(FromMM(mm(p['pads'][0][2])), FromMM(mm(p['pads'][0][3])))); fp.SetOrientationDegrees(p['turn'])
    for pad, (name, net, gx, gy) in zip(sorted(fp.Pads(), key=lambda q: int(q.GetNumber())), p['pads']):
        x, y = ToMM(pad.GetPosition().x), ToMM(pad.GetPosition().y)
        if math.hypot(x - mm(gx), y - mm(gy)) > 0.06: raise SystemExit(f'{ref}.{name}: the footprint has this pin at {x:.2f}, {y:.2f}, not {mm(gx):.2f}, {mm(gy):.2f}')
    return fp
def body(fp):
    """The outline of the part itself (fabrication layer), x0, y0, x1, y1 in mm."""
    xs, ys = [], []
    for item in fp.GraphicalItems():
        if item.GetLayer() == pcbnew.F_Fab and isinstance(item, pcbnew.FP_SHAPE):
            b = item.GetBoundingBox(); xs += [ToMM(b.GetLeft()), ToMM(b.GetRight())]; ys += [ToMM(b.GetTop()), ToMM(b.GetBottom())]
    return min(xs), min(ys), max(xs), max(ys)
FPS = {ref: footprint(ref) for ref in PARTS}
fit = []
solid = {ref: body(fp) for ref, fp in FPS.items()}
solid.update({k: v for k, v in MODULES.items()})
def overlap(a, b): return min(a[2], b[2]) - max(a[0], b[0]) > 0.01 and min(a[3], b[3]) - max(a[1], b[1]) > 0.01
for (a, A), (b, B) in itertools.combinations(solid.items(), 2):
    if overlap(A, B) and not ({a, b} == {'J6', 'DS3231 module, 18 x 14.5 mm, either side of J6'}): fit.append(f'{a} and {b} overlap')
for a, A in solid.items():
    if a not in ('J1', 'J2') and overlap(A, ESP32): fit.append(f'{a} is under the ESP32 board')
    if A[0] < 0 or A[1] < 0 or A[2] > BOARD_W or A[3] > BOARD_H: fit.append(f'{a} reaches over the board edge')
for a, A in list(solid.items()) + [('the ESP32 board', ESP32)]:
    for hx, hy in HOLES:
        gap = math.hypot(max(0, A[0] - hx, hx - A[2]), max(0, A[1] - hy, hy - A[3])) - SCREW_R
        if gap < 0.3: fit.append(f'{a} is {gap:.2f} mm from the screw head at {hx}, {hy}')
if ANTENNA[0] < NOTCH[0] or ANTENNA[1] < NOTCH[1] or ANTENNA[3] > NOTCH[3]: fit.append('the antenna is over the board')

# ---------------- routing grid ----------------
NX, NY = int(BOARD_W / G) + 1, int(BOARD_H / G) + 1
FREE, BLOCK = 0, -1
occ = [[[FREE] * NX for _ in range(NY)] for _ in range(2)]            # layer 0 = front (F.Cu), 1 = back (B.Cu): net index + 1, or BLOCK
ring = [[[FREE] * NX for _ in range(NY)] for _ in range(2)]           # cells next to a pad: only that pad's net may enter
novia = [[False] * NX for _ in range(NY)]
netid = {n: i + 1 for i, n in enumerate(NETS)}
pads = []                                                             # (part, pin name, net, gx, gy, library)
for ref, p in PARTS.items():
    for name, net, gx, gy in p['pads']: pads.append((ref, name, net, gx, gy, p['fp'][0]))
def inside(x, y, r): return r[0] <= x <= r[2] and r[1] <= y <= r[3]
def block_disc(xc, yc, r, owner=None):
    for gy in range(NY):
        for gx in range(NX):
            if math.hypot(gx * G - xc, gy * G - yc) < r:
                for L in (0, 1):
                    if owner is None: occ[L][gy][gx] = BLOCK
                    elif ring[L][gy][gx] in (FREE, owner): ring[L][gy][gx] = owner
                    else: ring[L][gy][gx] = BLOCK
for gy in range(NY):
    for gx in range(NX):
        x, y = gx * G, gy * G
        if x < 2.0 or y < 2.0 or x > BOARD_W - 2.0 or y > BOARD_H - 2.0 or inside(x, y, QUIET): occ[0][gy][gx] = occ[1][gy][gx] = BLOCK
        for name, r in MODULES.items():                               # nothing on the front, and no vias, where a module lies on the board
            if not name.startswith('DS3231') and inside(x, y, (r[0] - 0.8, r[1] - 0.8, r[2] + 0.8, r[3] + 0.8)): occ[0][gy][gx] = BLOCK; novia[gy][gx] = True
        if inside(x, y, LABELS): novia[gy][gx] = True
for hx, hy in HOLES: block_disc(hx, hy, SCREW_R + 0.8)
for ref, name, net, gx, gy, lib in pads:
    block_disc(gx * G, gy * G, BLOCK_R.get(lib, 1.7), netid.get(net, 99))   # 99: an unconnected pad, nobody may come near
for ref, name, net, gx, gy, lib in pads:
    for L in (0, 1): occ[L][gy][gx] = netid.get(net, BLOCK) if net else BLOCK
def allowed(L, gx, gy, nid):
    if not (0 <= gx < NX and 0 <= gy < NY): return False
    return occ[L][gy][gx] in (FREE, nid) and ring[L][gy][gx] in (FREE, nid)
padcell = {(gx, gy): netid.get(net, 0) for ref, name, net, gx, gy, lib in pads}
def via_ok(gx, gy, nid):
    """A via may go where no other net's pad is close by on either layer. On this grid, neighbouring vias and tracks keep enough distance."""
    if any(math.hypot(gx - px, gy - py) * G < 2.0 and netid.get(net, 0) != nid for ref, name, net, px, py, lib in pads): return False
    return not novia[gy][gx] and ring[0][gy][gx] in (FREE, nid) and ring[1][gy][gx] in (FREE, nid)

def route(net):
    """Connect all pads of one net: each pad in turn is joined to the copper the net already has (Dijkstra on the two-layer grid)."""
    nid = netid[net]; mine = [(gx, gy) for ref, name, n, gx, gy, lib in pads if n == net]
    cells = {(L, mine[0][0], mine[0][1]) for L in (0, 1)}; segs = []; vias = []
    for (sx, sy) in mine[1:]:
        best = {(L, sx, sy): 0 for L in (0, 1)}; prev = {}; heap = [(0, L, sx, sy) for L in (0, 1)]; goal = None
        while heap:
            cost, L, gx, gy = heapq.heappop(heap)
            if cost > best.get((L, gx, gy), 1e9): continue
            if (L, gx, gy) in cells: goal = (L, gx, gy); break
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                nx, ny = gx + dx, gy + dy
                if not allowed(L, nx, ny, nid): continue
                step = 1 + (0.6 if (L == 0 and dy) or (L == 1 and dx) else 0)      # front prefers left-right, back prefers up-down
                if prev.get((L, gx, gy)) and prev[(L, gx, gy)][0] == L:
                    px, py = prev[(L, gx, gy)][1:]
                    if (gx - px, gy - py) != (dx, dy): step += 1.5                  # fewer corners
                c = cost + step
                if c < best.get((L, nx, ny), 1e9): best[(L, nx, ny)] = c; prev[(L, nx, ny)] = (L, gx, gy); heapq.heappush(heap, (c, L, nx, ny))
            O = 1 - L                                                              # change layer: free at one of the net's own pads, a via elsewhere
            own_pad = padcell.get((gx, gy)) == nid
            if allowed(O, gx, gy, nid) and (own_pad or ((gx, gy) not in padcell and via_ok(gx, gy, nid))):
                c = cost + (0 if own_pad else 6)
                if c < best.get((O, gx, gy), 1e9): best[(O, gx, gy)] = c; prev[(O, gx, gy)] = (L, gx, gy); heapq.heappush(heap, (c, O, gx, gy))
        if goal is None: raise SystemExit(f'no route for {net} from pad at {(sx, sy)}')
        path = [goal]
        while path[-1] in prev: path.append(prev[path[-1]])                       # walk back to the pad the search started from
        for a, b in zip(path, path[1:]):
            if a[0] != b[0]:
                if padcell.get((a[1], a[2])) != nid: vias.append((a[1], a[2]))
            else: segs.append((a[0], a[1], a[2], b[1], b[2]))
        for (L, gx, gy) in path:
            cells.add((L, gx, gy)); occ[L][gy][gx] = nid
            if padcell.get((gx, gy)) == nid or (gx, gy) in vias: cells.add((1 - L, gx, gy)); occ[1 - L][gy][gx] = nid
    return segs, vias
routes = {net: route(net) for net in ROUTE_ORDER}

# ---------------- independent connection check on the routed geometry (union-find) ----------------
parent = {}
def find(a):
    parent.setdefault(a, a)
    while parent[a] != a: parent[a] = parent[parent[a]]; a = parent[a]
    return a
def union(a, b): parent[find(a)] = find(b)
for ref, name, net, gx, gy, lib in pads: union((0, gx, gy), (1, gx, gy))           # a through-hole pad joins both layers
for net, (segs, vias) in routes.items():
    for (L, x0, y0, x1, y1) in segs: union((L, x0, y0), (L, x1, y1))
    for (gx, gy) in vias: union((0, gx, gy), (1, gx, gy))
groups = {}
for ref, name, net, gx, gy, lib in pads: groups.setdefault(find((0, gx, gy)), []).append((ref, name, net))
problems = []
for members in groups.values():
    if len({m[2] for m in members}) > 1: problems.append(f'SHORT: {members}')
for net in NETS:
    pieces = {find((0, gx, gy)) for ref, name, n, gx, gy, lib in pads if n == net}
    if len(pieces) != 1: problems.append(f'OPEN: net {net} is in {len(pieces)} pieces')
for ref, name, net, gx, gy, lib in pads:
    if not net and len(groups[find((0, gx, gy))]) != 1: problems.append(f'unused pin {ref}.{name} is connected to something')

def merged(segs):
    """Merge cell steps into straight tracks."""
    out = []; by = {}
    for (L, x0, y0, x1, y1) in segs:
        if (x0, y0) > (x1, y1): x0, y0, x1, y1 = x1, y1, x0, y0
        by.setdefault((L, 'h', y0) if y0 == y1 else (L, 'v', x0), set()).add((x0, y0, x1, y1))
    for (L, d, c), ss in by.items():
        ss = sorted(ss); cur = list(ss[0])
        for s in ss[1:]:
            if (s[0], s[1]) == (cur[2], cur[3]): cur[2], cur[3] = s[2], s[3]
            else: out.append((L, *cur)); cur = list(s)
        out.append((L, *cur))
    return out

# ---------------- KiCad board ----------------
FILE = os.path.join(OUT, 'carrier_board.kicad_pcb')
board = pcbnew.BOARD()
P = lambda x, y: VECTOR2I(FromMM(x), FromMM(y))
knets = {}
for n in NETS: knets[n] = pcbnew.NETINFO_ITEM(board, n); board.Add(knets[n])
def text(s, x, y, size=1.3, angle=0, just=None):
    t = pcbnew.PCB_TEXT(board); t.SetText(s); t.SetPosition(P(x, y)); t.SetLayer(pcbnew.F_SilkS); t.SetTextSize(VECTOR2I(FromMM(size), FromMM(size)))
    t.SetTextThickness(FromMM(max(0.15, size * 0.14)))
    if angle: t.SetTextAngle(pcbnew.EDA_ANGLE(angle, pcbnew.DEGREES_T))
    if just: t.SetHorizJustify(pcbnew.GR_TEXT_H_ALIGN_LEFT if just == 'left' else pcbnew.GR_TEXT_H_ALIGN_RIGHT)
    board.Add(t)
def line(x0, y0, x1, y1, layer=pcbnew.F_SilkS, w=0.15, dash=False):
    n = max(1, round(math.hypot(x1 - x0, y1 - y0) / 2)) if dash else 1                # dashes: one every 2 mm, 1.2 mm long
    for i in range(n):
        f, g = i / n, (i + (0.6 if dash else 1)) / n
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_SEGMENT); s.SetLayer(layer); s.SetWidth(FromMM(w))
        s.SetStart(P(x0 + (x1 - x0) * f, y0 + (y1 - y0) * f)); s.SetEnd(P(x0 + (x1 - x0) * g, y0 + (y1 - y0) * g)); board.Add(s)
def outline(points, layer=pcbnew.F_SilkS, w=0.15, dash=False, close=True):
    for a, b in zip(points, points[1:] + points[:1] if close else points[1:]): line(*a, *b, layer, w, dash)
def box(r): return [(r[0], r[1]), (r[2], r[1]), (r[2], r[3]), (r[0], r[3])]
outline([(0, 0), (BOARD_W, 0), (BOARD_W, NOTCH[1]), (NOTCH[0], NOTCH[1]), (NOTCH[0], NOTCH[3]), (BOARD_W, NOTCH[3]), (BOARD_W, BOARD_H), (0, BOARD_H)], pcbnew.Edge_Cuts, 0.1)
# design rules the check is run against (within what low-cost board makers offer)
ds = board.GetDesignSettings(); ds.m_MinClearance = FromMM(0.2); ds.m_TrackMinWidth = FromMM(0.25); ds.m_ViasMinSize = FromMM(0.6); ds.m_MinThroughDrill = FromMM(0.3)
ds.m_HoleClearance = FromMM(0.25); ds.m_HoleToHoleMin = FromMM(0.5); ds.m_CopperEdgeClearance = FromMM(0.5)
nc = ds.m_NetSettings.m_DefaultNetClass; nc.SetClearance(FromMM(0.25)); nc.SetTrackWidth(FromMM(SIGNAL_W)); nc.SetViaDiameter(FromMM(VIA_D)); nc.SetViaDrill(FromMM(VIA_DRILL))
def hide_texts(fp):
    fp.Reference().SetVisible(False); fp.Value().SetVisible(False)
for ref, fp in FPS.items():
    board.Add(fp); hide_texts(fp)
    for pad, (name, net, gx, gy) in zip(sorted(fp.Pads(), key=lambda q: int(q.GetNumber())), PARTS[ref]['pads']):
        pad.SetPinFunction(name)
        if net: pad.SetNet(knets[net])
for i, (hx, hy) in enumerate(HOLES):
    fp = pcbnew.FootprintLoad(os.path.join(LIB, 'MountingHole.pretty'), 'MountingHole_3.2mm_M3'); fp.SetFPID(pcbnew.LIB_ID('MountingHole', 'MountingHole_3.2mm_M3'))
    fp.SetReference(f'H{i + 1}'); fp.SetValue('M3 hole'); fp.SetPosition(P(hx, hy)); board.Add(fp); hide_texts(fp)
    c = pcbnew.PCB_SHAPE(board); c.SetShape(pcbnew.SHAPE_T_CIRCLE); c.SetCenter(P(hx, hy)); c.SetEnd(P(hx + SCREW_R, hy)); c.SetLayer(pcbnew.F_SilkS); c.SetWidth(FromMM(0.15)); board.Add(c)   # screw head
ntracks = nvias = 0; length = {}
for net, (segs, vias) in routes.items():
    for (L, x0, y0, x1, y1) in merged(segs):
        t = pcbnew.PCB_TRACK(board); t.SetStart(P(mm(x0), mm(y0))); t.SetEnd(P(mm(x1), mm(y1))); t.SetWidth(FromMM(WIDTH.get(net, SIGNAL_W))); t.SetLayer(pcbnew.F_Cu if L == 0 else pcbnew.B_Cu)
        t.SetNet(knets[net]); board.Add(t); ntracks += 1; length[net] = length.get(net, 0) + (abs(x1 - x0) + abs(y1 - y0)) * G
    for (gx, gy) in sorted(set(vias)):
        v = pcbnew.PCB_VIA(board); v.SetPosition(P(mm(gx), mm(gy))); v.SetViaType(pcbnew.VIATYPE_THROUGH); v.SetWidth(FromMM(VIA_D)); v.SetDrill(FromMM(VIA_DRILL))
        v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(knets[net]); board.Add(v); nvias += 1

# silkscreen: what goes where, and every pin name
def pin_labels(ref, side, size=1.0, away=None, skip=None):
    for name, net, gx, gy in PARTS[ref]['pads']:
        if name == skip: continue
        x, y = mm(gx), mm(gy)
        if side == 'above': text(name, x, y - (away or 2.0), size, 90, 'left')
        if side == 'below': text(name, x, y + (away or 2.0), size, 90, 'right')
        if side == 'left': text(name, x - (away or 1.9), y, size, 0, 'right')
        if side == 'over': text(name, x, y - away, size)
        if side == 'under': text(name, x, y + away, size)
pin_labels('J1', 'below', skip='EN'); pin_labels('J2', 'above', skip='D23')
text('EN', mm(EX + 28), mm(EY1) - 2.6, 1.0); text('D23', mm(EX + 28), mm(EY2) + 2.7, 1.0)
outline([(mm(EX) - 1.9, ESP32[1]), (ESP32[0], ESP32[1]), (ESP32[0], ESP32[3]), (mm(EX) - 1.9, ESP32[3])], close=False)
text('ESP32 DevKit (30-pin)', 76.5, mm(24), 1.6); text('USB', ESP32[0] + 2.2, mm(24), 1.2, 90); text('antenna', 94.6, mm(24), 1.0, 90)
pin_labels('J3', 'under', 1.2, 5.4); text('J3  5 V IN', mm(12), 2.2, 1.2)
text('C1', mm(19), 11.8, 1.0)
pin_labels('J4', 'left'); text('J4', mm(26), 2.3, 1.0); outline(box(MODULES['buzzer module, 33 x 13 mm'])); text('buzzer module', 52.5, 7.4, 1.2); text('33 x 13 mm, lead to J4', 52.5, 9.8, 1.0)
outline(box(MODULES['microSD module, 42 x 24 mm'])); text('microSD module', 23.5, 28.0, 1.5); text('42 x 24 mm, lead to J5', 23.5, 31.0, 1.1); text('card', 4.4, 30.0, 1.0, 90)
pin_labels('J5', 'below'); text('J5', mm(24) - 3.0, mm(37), 1.0)
m = MODULES['DS3231 module, 18 x 14.5 mm, either side of J6']; outline(box(m), dash=True)
pin_labels('J6', 'left'); text('DS3231 module', 76.0, 60.9, 1.2); text('either side of J6', 76.0, 63.2, 1.0)
pin_labels('J7', 'over', 1.2, 5.4); text('J7  DS18B20 PROBE', mm(14) + 1.0, 68.5, 1.1)
text('R1 4k7', mm(14), mm(43) - 2.4, 1.0)
text('COLD-CHAIN LOGGER CARRIER  rev C', 60.0, 68.2, 1.3)
pcbnew.SaveBoard(FILE, board)

# ---------------- KiCad's design-rule check, on the saved file ----------------
report = os.path.join(OUT, 'carrier_board_drc.txt')
pcbnew.WriteDRCReport(pcbnew.LoadBoard(FILE), report, pcbnew.EDA_UNITS_MILLIMETRES, True)
drc = open(report).read()
with open(report, 'w') as f: f.write(drc.replace(OUT + os.sep, ''))

with open(os.path.join(OUT, 'carrier_board_connections.csv'), 'w', newline='') as f:
    w = csv.writer(f); w.writerow(['connector', 'what it takes', 'pin', 'pin label', 'net', 'x_mm', 'y_mm'])
    for r, p in PARTS.items():
        for i, (n, net, gx, gy) in enumerate(p['pads']): w.writerow([r, p['value'], i + 1, n, net or 'not connected', mm(gx), mm(gy)])
near = lambda leave_out: min(math.hypot(max(0, ANTENNA[0] - max(x0, x1) * G, min(x0, x1) * G - ANTENNA[2]), max(0, ANTENNA[1] - max(y0, y1) * G, min(y0, y1) * G - ANTENNA[3])) - WIDTH.get(net, SIGNAL_W) / 2
           for net, (segs, vias) in routes.items() for (L, x0, y0, x1, y1) in merged(segs) if net not in leave_out)
print('pads', len(pads), '| nets', len(NETS), '| tracks', ntracks, '| vias', nvias, '| copper length mm', round(sum(length.values()), 1), '| nearest track to the antenna mm', round(near(()), 1), '(from the last two pins, D22 and D23); any other', round(near(('SCL', 'SD_MOSI')), 1))
print('fit check:', 'OK - every part has its place, clear of the others, the edge and the screws' if not fit else fit)
print('own connection check:', 'OK - every net in one piece, no two nets joined' if not problems else problems)
print("KiCad's check:", ' '.join(l.strip('* ') + '.' for l in drc.splitlines() if l.startswith('** Found')))
sys.exit(1 if problems or fit else 0)
