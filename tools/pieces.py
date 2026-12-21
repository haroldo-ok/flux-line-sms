#!/usr/bin/env python3
"""FLUXLINE piece library + track definitions.

A track is a list of reusable *pieces*. Every piece is built as real 3D
polygons in its own local space and pre-rendered once (render.c); tracks only
say in which order pieces are played and with which palette.

Seamless joins without knowing the neighbours:
  * every piece starts with the same CANONICAL lead-in: LEAD metres of level
    straight with the same lane dashes and pylons;
  * the camera sees only DRAW metres of track ahead (DRAW <= LEAD), and while
    rendering a piece the track beyond its end is that canonical straight;
  => the view from the start of ANY piece is identical (frame "J"), and the
     last frames of any piece show exactly what the next piece's lead-in is.

Path = a moving orthonormal frame (T forward, R right, N up) integrated per
metre from yaw / pitch / roll rates, so curves, crests, LOOPS (pitch through
360 deg, with a sideways shift so the exit clears the entry) and CORKSCREWS
(roll through 360 deg) are all the same machinery.

Outputs
  out/pieces_tris.bin   triangles tagged (piece, segment)
  out/pieces_cams.bin   one camera per piece frame (+ continuation flags)
  out/sidecar.bin       128-byte projection record per piece frame
  out/pieces.json       lengths, frame offsets, curvature, pads, tracks
"""
import json, math, os, struct, sys
import numpy as np

OUT = sys.argv[1] if len(sys.argv) > 1 else 'out'
os.makedirs(OUT, exist_ok=True)

LEAD = 40            # canonical straight at the start of every piece (m)
DRAW = 40            # draw distance along the track (m)
HALF_W = 7.0
CAM_H = 3.0
SHIP_D = 12
FOCAL = 1024 / (2 * math.pi)
WIN_W, WIN_H, HORIZON = 256, 160, 72
SAMPLE_D = [7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 25, 28, 31, 34, 37, 40, 44]
SUB = 8              # integration sub-steps per metre

# BG palette roles (index -> meaning; each track gives its own colours)
C_BLACK, C_WHITE = 0, 1
C_SKY_TOP, C_SKY_MID, C_SKY_LOW = 2, 3, 4
C_GROUND, C_HAZE = 5, 6
C_ROAD, C_SKIRT, C_BARRIER = 7, 8, 9
C_TOP_L, C_TOP_R = 10, 11
C_BOOST, C_BOOST2 = 12, 13
C_ACCENT, C_BLOCK = 14, 15

# ------------------------------------------------------------------ maths
def rot(v, axis, ang):
    """Rodrigues rotation of v about unit axis by ang."""
    c, s = math.cos(ang), math.sin(ang)
    return v * c + np.cross(axis, v) * s + axis * np.dot(axis, v) * (1 - c)

def ease(u, a=0.6):
    """angle profile 0..1 with softened ends: integral of (1 - a cos 2pi u)."""
    return u - a * math.sin(2 * math.pi * u) / (2 * math.pi)

# ------------------------------------------------------------------ piece paths
def integrate(L, rates):
    """rates(s) -> (yaw, pitch, roll) in rad/m. yaw>0 = left, pitch>0 = nose up,
    roll>0 = right side goes down. Returns P,T,R,N arrays of length L+1."""
    P = np.zeros(3); T = np.array([0., 0., 1.]); R = np.array([1., 0., 0.]); N = np.array([0., 1., 0.])
    Ps, Ts, Rs, Ns = [P.copy()], [T.copy()], [R.copy()], [N.copy()]
    for s in range(L):
        for k in range(SUB):
            ss = s + (k + 0.5) / SUB
            y, p, r = rates(ss)
            h = 1.0 / SUB
            if y:
                T = rot(T, N, -y * h); R = rot(R, N, -y * h)
            if p:
                T = rot(T, R, -p * h); N = rot(N, R, -p * h)
            if r:
                R = rot(R, T, -r * h); N = rot(N, T, -r * h)
            P = P + T * h
            # re-orthonormalise
            T /= np.linalg.norm(T); R -= T * np.dot(R, T); R /= np.linalg.norm(R)
            N = np.cross(T, R)
        Ps.append(P.copy()); Ts.append(T.copy()); Rs.append(R.copy()); Ns.append(N.copy())
    return np.array(Ps), np.array(Ts), np.array(Rs), np.array(Ns)

def seg_profile(L0, L1, fn):
    """fn(u) active for s in [L0, L1)."""
    def f(s):
        if L0 <= s < L1: return fn((s - L0) / (L1 - L0), L1 - L0)
        return (0.0, 0.0, 0.0)
    return f

def piece_def(kind):
    """-> (length, rates fn, bank fn, extras)"""
    TAIL = 12
    if kind in ('start', 'straight', 'boost_l', 'boost_r', 'boost_c', 'weapon_l', 'weapon_r', 'weapon_c'):
        return LEAD + 40, (lambda s: (0, 0, 0))
    if kind in ('left', 'right', 'hairpin_l', 'hairpin_r'):
        ang = math.pi / 2 if kind in ('left', 'right') else math.pi
        R = 45.0 if kind in ('left', 'right') else 28.0
        arc = int(round(ang * R * 1.25))                 # eased: a bit longer than R*ang
        sgn = 1 if kind in ('left', 'hairpin_l') else -1
        L = LEAD + arc + TAIL
        prof = seg_profile(LEAD, LEAD + arc,
                           lambda u, n: (sgn * ang / n * (1 - math.cos(2 * math.pi * u)), 0, 0))
        return L, prof
    if kind == 'sbend':
        ang = math.radians(50); arc = 44
        L = LEAD + 2 * arc + TAIL
        p1 = seg_profile(LEAD, LEAD + arc, lambda u, n: (ang / n * (1 - math.cos(2 * math.pi * u)), 0, 0))
        p2 = seg_profile(LEAD + arc, LEAD + 2 * arc, lambda u, n: (-ang / n * (1 - math.cos(2 * math.pi * u)), 0, 0))
        return L, (lambda s: tuple(a + b for a, b in zip(p1(s), p2(s))))
    if kind == 'hill':
        n = 110; B = 0.13
        L = LEAD + n + TAIL
        # pitch angle = B sin(2 pi u)  ->  climb, crest, drop, level out
        return L, seg_profile(LEAD, LEAD + n, lambda u, nn: (0, B * 2 * math.pi / nn * math.cos(2 * math.pi * u), 0))
    if kind == 'loop':                    # geometry: loop_path()
        return LEAD + 170 + TAIL, (lambda s: (0, 0, 0))
    if kind == 'corkscrew':
        n = 130
        L = LEAD + n + TAIL
        return L, seg_profile(LEAD, LEAD + n,
                              lambda u, nn: (0, 0, 2 * math.pi / nn * (1 - 0.6 * math.cos(2 * math.pi * u))))
    raise ValueError(kind)

PIECES = ['start', 'straight', 'boost_l', 'boost_r', 'boost_c', 'left', 'right',
          'hairpin_l', 'hairpin_r', 'sbend', 'hill', 'loop', 'corkscrew',
          'weapon_l', 'weapon_r', 'weapon_c']
WEAPON_LAT = {'weapon_l': -3.8, 'weapon_r': 3.8, 'weapon_c': 0.0}
WPAD_S, WPAD_LEN = LEAD + 12, 6

# ------------------------------------------------------------------ tracks
TRACKS = [
    dict(name='NEON CAUSEWAY', sub='NIGHT CITY - 1 LOOP',
         pieces=['start', 'boost_c', 'left', 'weapon_c', 'loop', 'right', 'boost_l',
                 'hairpin_l', 'sbend', 'hill', 'boost_r', 'right', 'weapon_l', 'left'],
         pal=[(0,0,0),(3,3,3),(0,0,1),(1,0,2),(3,1,2),(0,1,1),(1,1,2),(1,1,1),
              (0,0,1),(2,0,0),(3,3,3),(3,3,0),(0,3,3),(0,1,3),(3,3,0),(3,0,2)]),
    dict(name='SOLAR RIFT', sub='DESERT DAY - CORKSCREW',
         pieces=['start', 'weapon_r', 'right', 'boost_r', 'corkscrew', 'left', 'hill',
                 'hairpin_r', 'boost_c', 'sbend', 'left', 'hill', 'weapon_c', 'right'],
         pal=[(0,0,0),(3,3,3),(1,2,3),(2,3,3),(3,3,2),(2,1,0),(3,2,1),(1,1,1),
              (1,0,0),(3,1,0),(3,3,3),(2,0,0),(0,3,3),(0,1,2),(3,3,0),(2,0,0)]),
    dict(name='GLACIER SPIRE', sub='ICE FIELD - LOOP + CORKSCREW',
         pieces=['start', 'boost_l', 'left', 'loop', 'weapon_l', 'hairpin_r', 'corkscrew',
                 'boost_r', 'left', 'sbend', 'right', 'weapon_c', 'right'],
         pal=[(0,0,0),(3,3,3),(0,1,3),(1,2,3),(2,3,3),(2,3,3),(3,3,3),(1,1,2),
              (1,2,3),(0,1,2),(3,3,3),(0,3,3),(3,0,3),(1,0,2),(0,3,3),(0,2,3)]),
    dict(name='VERDANT HELIX', sub='JUNGLE DUSK - DOUBLE LOOP',
         pieces=['start', 'boost_c', 'loop', 'right', 'weapon_r', 'corkscrew', 'hairpin_l', 'boost_r',
                 'hill', 'left', 'loop', 'sbend', 'right', 'weapon_c', 'hairpin_r'],
         pal=[(0,0,0),(3,3,3),(0,1,0),(0,2,1),(2,3,1),(0,1,0),(1,2,1),(1,1,1),
              (0,1,0),(2,2,0),(3,3,3),(1,3,0),(3,0,3),(1,0,1),(3,3,0),(1,2,0)]),
]
LINE_POS = LEAD + 4          # start/finish gate inside the START piece

# ------------------------------------------------------------------ geometry
tris = []      # (piece, seg, col, far, lod, maxd, 9 floats)
LODS = dict(far=None, lod=255, maxd=255)

class Builder:
    def __init__(self, pid, P, T, R, N, bank):
        self.pid, self.P, self.T, self.R, self.N, self.bank = pid, P, T, R, N, bank

    def pt(self, s, lat, up=0.0):
        """point on the (banked) road surface frame at metre s (float ok)."""
        i = int(min(max(s, 0), len(self.P) - 1))
        f = min(max(s - i, 0.0), 1.0)
        j = min(i + 1, len(self.P) - 1)
        P = self.P[i] * (1 - f) + self.P[j] * f
        R = self.R[i] * (1 - f) + self.R[j] * f
        N = self.N[i] * (1 - f) + self.N[j] * f
        b = self.bank[i]
        Rb = R * math.cos(b) + N * math.sin(b)
        Nb = N * math.cos(b) - R * math.sin(b)
        return tuple(P + Rb * lat + Nb * up)

    def tri(self, seg, col, a, b, c):
        t = (col, LODS['far'] if LODS['far'] is not None else col, LODS['lod'], LODS['maxd'])
        tris.append((self.pid, seg, t, a + b + c))

    def quad(self, seg, col, a, b, c, d):
        self.tri(seg, col, a, b, c); self.tri(seg, col, a, c, d)

    def box(self, seg, s, lat, w, d, h, top, side1, side2):
        def p(u, v, y): return self.pt(s + v, lat + u, y)
        u0, u1, v0, v1 = -w/2, w/2, -d/2, d/2
        self.quad(seg, side1, p(u0, v0, 0), p(u1, v0, 0), p(u1, v0, h), p(u0, v0, h))
        self.quad(seg, side2, p(u0, v0, 0), p(u0, v0, h), p(u0, v1, h), p(u0, v1, 0))
        self.quad(seg, side2, p(u1, v0, 0), p(u1, v1, 0), p(u1, v1, h), p(u1, v0, h))
        self.quad(seg, side1, p(u0, v1, 0), p(u0, v1, h), p(u1, v1, h), p(u1, v1, 0))
        self.quad(seg, top, p(u0, v0, h), p(u1, v0, h), p(u1, v1, h), p(u0, v1, h))

LANES = [-HALF_W, -6.75, -2.45, -2.2, 2.2, 2.45, 6.75, HALF_W]

def road_segment(B, seg, s, rel):
    """one metre of road + barriers. `rel` = metre index relative to the start
    of the stretch's own piece (dash / pylon phase)."""
    j = s + 1
    dash = (rel % 9) < 3
    for k in range(len(LANES) - 1):
        a, b = LANES[k], LANES[k + 1]
        if k in (0, 6): col = C_WHITE
        elif k in (2, 4): col = C_WHITE if dash else C_ROAD
        else: col = C_ROAD
        LODS.update(far=C_WHITE if k in (2, 4) else None, lod=22, maxd=255)
        B.quad(seg, col, B.pt(s, a), B.pt(s, b), B.pt(j, b), B.pt(j, a))
    LODS.update(far=None, lod=255, maxd=255)
    for side in (-1, 1):
        x0, x1 = side * HALF_W, side * (HALF_W + 0.35)
        h = 0.9
        B.quad(seg, C_BARRIER, B.pt(s, x0), B.pt(j, x0), B.pt(j, x0, h), B.pt(s, x0, h))
        B.quad(seg, C_TOP_L if side < 0 else C_TOP_R, B.pt(s, x0, h), B.pt(j, x0, h), B.pt(j, x1, h), B.pt(s, x1, h))
        # outer face (visible on the far side of loops) + skirt
        B.quad(seg, C_BARRIER, B.pt(s, x1, h), B.pt(j, x1, h), B.pt(j, x1), B.pt(s, x1))
        a2, b2 = side * (HALF_W + 0.35), side * (HALF_W + 3.0)
        B.quad(seg, C_SKIRT, B.pt(s, a2), B.pt(s, b2, -0.02), B.pt(j, b2, -0.02), B.pt(j, a2))
    # underside of the deck (seen from inside loops / corkscrews)
    B.quad(seg, C_SKIRT, B.pt(s, -HALF_W, -0.3), B.pt(j, -HALF_W, -0.3), B.pt(j, HALF_W, -0.3), B.pt(s, HALF_W, -0.3))
    if rel % 20 == 10:                      # pylons
        LODS.update(maxd=DRAW + 2)
        for side in (-1, 1):
            B.box(seg, s, side * 9.0, 0.6, 0.6, 2.5, C_ACCENT, C_BLOCK, C_SKIRT)
        LODS.update(maxd=255)

LOOP_N, LOOP_SHIFT = 170, 18.0

def loop_path(total):
    """vertical loop built parametrically (exactly closes: level, unrolled,
    back at ground height) with a smooth sideways shift so the exit runs
    beside the entry."""
    Ps = []
    y = z = 0.0
    def lat(u): return LOOP_SHIFT * (u * u * (3 - 2 * u))
    for s in range(total + 1):
        if s <= LEAD: Ps.append((0.0, 0.0, float(s))); z = float(s); continue
        if s <= LEAD + LOOP_N:
            for k in range(SUB):
                u = (s - 1 - LEAD + (k + 0.5) / SUB) / LOOP_N
                phi = 2 * math.pi * ease(u)
                y += math.sin(phi) / SUB; z += math.cos(phi) / SUB
            u = (s - LEAD) / LOOP_N
            Ps.append((lat(u), y, z))
        else:
            z += 1.0; Ps.append((LOOP_SHIFT, 0.0, z))
    P = np.array(Ps)
    P[LEAD + LOOP_N:, 1] = 0.0
    T = np.gradient(P, axis=0); T /= np.linalg.norm(T, axis=1, keepdims=True)
    T[:LEAD + 1] = (0, 0, 1); T[LEAD + LOOP_N:] = (0, 0, 1)
    R = np.array([1.0, 0, 0]) - T * T[:, :1]
    R /= np.linalg.norm(R, axis=1, keepdims=True)
    N = np.cross(T, R)
    return P, T, R, N

def build_piece(pid, kind, seed):
    L, rates = piece_def(kind)
    total = L + DRAW + 4                    # piece + canonical continuation
    if kind == 'loop':
        P, T, R, N = loop_path(total)
    else:
        P, T, R, N = integrate(total, lambda s: rates(s) if s < L else (0, 0, 0))
    # surface banking on yaw curves (visual only)
    yawr = np.array([rates(s)[0] if s < L else 0 for s in range(total + 1)])
    bank = np.clip(yawr * 180.0, -0.16, 0.16)
    B = Builder(pid, P, T, R, N, bank)
    for s in range(total):
        rel = s if s < L else s - L
        road_segment(B, s, s, rel)
    if kind.startswith('boost'):
        lat = {'boost_l': -3.8, 'boost_r': 3.8, 'boost_c': 0.0}[kind]
        for s in range(LEAD + 10, LEAD + 18):
            B.quad(s, C_BOOST2, B.pt(s, lat - 1.5, 0.01), B.pt(s, lat + 1.5, 0.01),
                   B.pt(s + 1, lat + 1.5, 0.01), B.pt(s + 1, lat - 1.5, 0.01))
        for c in range(0, 8, 3):
            s = LEAD + 10 + c
            B.tri(s, C_BOOST, B.pt(s, lat - 1.3, 0.02), B.pt(s + 2, lat, 0.02), B.pt(s + 1, lat, 0.02))
            B.tri(s, C_BOOST, B.pt(s, lat + 1.3, 0.02), B.pt(s + 1, lat, 0.02), B.pt(s + 2, lat, 0.02))
    if kind.startswith('weapon'):           # weapon pad: accent square, black diamond
        lat = WEAPON_LAT[kind]
        s0, s1 = WPAD_S, WPAD_S + WPAD_LEN
        for s in range(s0, s1):
            B.quad(s, C_ACCENT, B.pt(s, lat - 1.5, 0.01), B.pt(s, lat + 1.5, 0.01),
                   B.pt(s + 1, lat + 1.5, 0.01), B.pt(s + 1, lat - 1.5, 0.01))
        mid = (s0 + s1) / 2
        B.quad(s0 + 1, C_BLACK, B.pt(s0 + 0.7, lat, 0.02), B.pt(mid, lat + 1.0, 0.02),
               B.pt(s1 - 0.7, lat, 0.02), B.pt(mid, lat - 1.0, 0.02))
        B.quad(s0 + 1, C_ACCENT, B.pt(s0 + 1.8, lat, 0.03), B.pt(mid, lat + 0.45, 0.03),
               B.pt(s1 - 1.8, lat, 0.03), B.pt(mid, lat - 0.45, 0.03))
    if kind == 'start':                     # start/finish gate towers + overhead bar
        for side in (-1, 1):
            B.box(LINE_POS, LINE_POS, side * 9.5, 1.4, 1.4, 6.0, C_WHITE, C_ACCENT, C_BARRIER)
        B.box(LINE_POS, LINE_POS, 0.0, 20.4, 1.0, 1.0, C_BARRIER, C_ACCENT, C_ACCENT)
        for c in range(14):                 # banner squares on the bar
            pass
    # neon blocks out in the field on flat pieces (never in lead-in / tail)
    rng = np.random.default_rng(seed)
    if kind not in ('loop', 'corkscrew'):
        LODS.update(maxd=DRAW + 2)
        for s in range(LEAD + 6, L - 14, 17):
            side = 1 if rng.random() < 0.5 else -1
            lat = side * rng.uniform(16, 34)
            p = P[s] + R[s] * lat
            d = np.min(np.linalg.norm(P[:L] - p, axis=1))
            if d < 13: continue
            w, dd, h = rng.uniform(4, 9), rng.uniform(4, 10), rng.uniform(1.0, 2.6)
            B.box(s, s, lat, w, dd, h, C_TOP_R, C_BLOCK, C_SKIRT)
        LODS.update(maxd=255)
    if kind == 'loop':                      # support struts under the loop crown
        LODS.update(maxd=DRAW + 2)
        for s in (LEAD + 60, LEAD + 85, LEAD + 110):
            for side in (-1, 1):
                top = B.pt(s, side * 8.0, 0)
                base = (top[0], 0.0, top[2])
                if top[1] < 6: continue
                t = 0.4
                a = (top[0] - t, top[1], top[2]); b2 = (top[0] + t, top[1], top[2])
                c = (base[0] + t, 0.0, base[2]); dpt = (base[0] - t, 0.0, base[2])
                B.quad(s, C_BLOCK, a, b2, c, dpt)
        LODS.update(maxd=255)
    return L, total, P, T, R, N, yawr, bank

# ------------------------------------------------------------------ cameras + sidecar
def camera(P, N, s):
    pos = P[s] + N[s] * CAM_H
    fwd = P[s + SHIP_D] - P[s]
    fwd /= np.linalg.norm(fwd)
    up = N[s] + N[s + SHIP_D // 2]
    up -= fwd * np.dot(up, fwd); up /= np.linalg.norm(up)
    right = np.cross(up, fwd)
    return pos, right, up, fwd

def project(cam, p):
    pos, right, up, fwd = cam
    d = np.asarray(p) - pos
    X, Y, Z = np.dot(d, right), np.dot(d, up), np.dot(d, fwd)
    if Z < 0.5: return None
    r = math.hypot(X, Z)
    return (128 + FOCAL * math.atan2(X, Z), HORIZON - FOCAL * Y / r)

info = dict(pieces=[], tracks=[], LEAD=LEAD, DRAW=DRAW, SHIP_D=SHIP_D,
            SAMPLE_D=SAMPLE_D, LINE_POS=LINE_POS, WIN_H=WIN_H, HORIZON=HORIZON)
cams_out = bytearray()
side_out = bytearray()
frame0 = 0
for pid, kind in enumerate(PIECES):
    L, total, P, T, R, N, yawr, bank = build_piece(pid, kind, 100 + pid)
    B = Builder(pid, P, T, R, N, bank)
    for k in range(L):
        cam = camera(P, N, k)
        cams_out += struct.pack('<HH12f', pid, k, *cam[0], *cam[1], *cam[2], *cam[3])
        rec = bytearray(128)
        for q, d in enumerate(SAMPLE_D):
            a = project(cam, B.pt(k + d, 0))
            b = project(cam, B.pt(k + d, 1.0))
            if a is None or b is None:
                x, y, lx, ly = -32000, -32000, 0, 0
            else:
                x, y = int(round(a[0])), int(round(a[1]))
                lx = int(round((b[0] - a[0]) * 4)); ly = int(round((b[1] - a[1]) * 4))
            x = max(-32000, min(32000, x)); y = max(-32000, min(32000, y))
            lx = max(-127, min(127, lx)); ly = max(-127, min(127, ly))
            struct.pack_into('<hhbb', rec, 8 + q * 6, x, y, lx, ly)
        side_out += rec
    curv = [int(max(-127, min(127, round(yawr[s] * 2048)))) for s in range(L)]
    # along-track grade for gravity: sin(climb angle) * 126, even; odd = upside down
    grade = []
    for s_ in range(L):
        g = int(max(-63, min(63, round(float(T[s_][1]) * 63)))) * 2
        grade.append(g + (1 if float(N[s_][1]) < -0.25 else 0))
    pads = []
    if kind.startswith('boost'):
        pads.append((LEAD + 10, {'boost_l': -3.8, 'boost_r': 3.8, 'boost_c': 0.0}[kind], 0))
    if kind.startswith('weapon'):
        pads.append((WPAD_S, WEAPON_LAT[kind], 1))
    info['pieces'].append(dict(kind=kind, len=L, frame0=frame0, curv=curv, grade=grade, pads=pads))
    print(f'piece {pid:2d} {kind:10s} len {L:3d}  frames {frame0}..{frame0 + L - 1}'
          f'  end heading {math.degrees(math.atan2(T[L][0], T[L][2])):+6.1f}  '
          f'end elev {P[L][1]:+5.2f}  max elev {P[:L, 1].max():5.1f}')
    frame0 += L

for t in TRACKS:
    L = sum(info['pieces'][PIECES.index(k)]['len'] for k in t['pieces'])
    t2 = dict(t); t2['ids'] = [PIECES.index(k) for k in t['pieces']]; t2['len'] = L
    info['tracks'].append(t2)
    print(f"track {t['name']:15s} {len(t['pieces'])} pieces, lap {L} m")

with open(os.path.join(OUT, 'pieces_tris.bin'), 'wb') as f:
    f.write(struct.pack('<I', len(tris)))
    for pid, seg, col, v in tris:
        f.write(struct.pack('<HH4B9f', pid, seg, *col, *v))
with open(os.path.join(OUT, 'pieces_cams.bin'), 'wb') as f:
    f.write(struct.pack('<I', frame0)); f.write(cams_out)
open(os.path.join(OUT, 'sidecar.bin'), 'wb').write(side_out)
json.dump(info, open(os.path.join(OUT, 'pieces.json'), 'w'))
print(f'{len(tris)} triangles, {frame0} piece frames')
