#!/usr/bin/env python3
"""FLUXLINE track generator.

Builds a closed-loop anti-gravity race circuit as real 3D polygons, plus
everything the SMS-side simulation needs to know about the world the
pre-rendered video shows (the "sidecar"):

  out/track_tris.bin   triangles for the offline rasterizer (render.c)
  out/track_cams.bin   one camera per track position (1 position = 1 metre)
  out/sidecar.bin      128-byte record per position: screen projection of the
                       centreline at fixed distances ahead (for drawing the
                       player / rival ships onto the curving, undulating road)
  gen/track_tables.c/h curvature, sky-parallax scroll, boost pads (in code ROM)
  out/track_top.png    top-down map, for eyeballing the layout
"""
import math, struct, os, sys
import numpy as np

N = 2048                 # positions per lap (1 m each)
HALF_W = 7.0             # road half width (m)
CAM_H = 3.0              # camera height above road
SHIP_D = 12              # player ship sits this far ahead of the camera
FOCAL = 1024/(2*math.pi) # px per radian: cylindrical projection, one lap = 4 x 256 px of hscroll
WIN_W, WIN_H = 256, 88   # video window (horizon on row 0)
SAMPLE_D = [7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 25, 28, 32,
            37, 43, 50, 58, 68, 80, 95, 112]     # sidecar sample distances

# palette indices (BG palette, see tools/assets.py)
C_BLACK, C_WHITE = 0, 1
C_GROUND = 6
C_GROUND2 = 7
C_ROAD, C_ROAD2 = 8, 9
C_BAR_A, C_BAR_B = 10, 11
C_BOOST, C_BOOST2 = 12, 13
C_YELLOW = 14
C_PYLON = 15
C_BLD_DARK, C_BLD = 5, 4

OUT = sys.argv[1] if len(sys.argv) > 1 else 'out'
GEN = sys.argv[2] if len(sys.argv) > 2 else 'gen'
os.makedirs(OUT, exist_ok=True); os.makedirs(GEN, exist_ok=True)

# ---------------------------------------------------------------- centreline
CTRL = [(0, 0), (120, -10), (230, -10), (330, 20), (380, 90), (350, 160),
        (280, 175), (230, 215), (250, 280), (320, 300), (380, 350),
        (360, 430), (270, 460), (170, 430), (120, 360), (60, 380),
        (-10, 430), (-90, 410), (-120, 330), (-80, 260), (-120, 190),
        (-140, 110), (-100, 30)]

def catmull(pts, n_per=200):
    P = np.array(pts, float); m = len(P); out = []
    for i in range(m):
        p0, p1, p2, p3 = P[(i-1) % m], P[i], P[(i+1) % m], P[(i+2) % m]
        for t in np.linspace(0, 1, n_per, endpoint=False):
            t2, t3 = t*t, t*t*t
            out.append(0.5*((2*p1) + (-p0+p2)*t + (2*p0-5*p1+4*p2-p3)*t2 +
                            (-p0+3*p1-3*p2+p3)*t3))
    return np.array(out)

dense = catmull(CTRL)
seg = np.linalg.norm(np.diff(np.vstack([dense, dense[:1]]), axis=0), axis=1)
L = seg.sum()
scale = N / L
dense *= scale
cum = np.concatenate([[0], np.cumsum(seg*scale)])
# resample at exactly 1 m
xs = np.interp(np.arange(N), cum, np.append(dense[:, 0], dense[0, 0]))
zs = np.interp(np.arange(N), cum, np.append(dense[:, 1], dense[0, 1]))
cen = np.stack([xs, zs], 1)
# smooth a little (periodic)
for _ in range(3):
    cen = 0.25*np.roll(cen, 1, 0) + 0.5*cen + 0.25*np.roll(cen, -1, 0)
tang = np.roll(cen, -1, 0) - np.roll(cen, 1, 0)
tang /= np.linalg.norm(tang, axis=1, keepdims=True)
norm_r = np.stack([tang[:, 1], -tang[:, 0]], 1)     # right-hand normal
heading = np.unwrap(np.arctan2(tang[:, 1], tang[:, 0]))
dh = np.diff(np.append(heading, heading[0] + (heading[-1]-heading[0]) +
                       (heading[1]-heading[0])))
curv = np.gradient(heading)                        # rad per metre (+ = left)
for _ in range(6):
    curv = 0.25*np.roll(curv, 1) + 0.5*curv + 0.25*np.roll(curv, -1)
print(f'track length scale {scale:.3f}; min radius {1/np.abs(curv).max():.1f} m;'
      f' total turn {math.degrees(heading[-1]-heading[0]):.0f} deg')

# elevation: gentle undulations so the road never climbs past the eye line
s = np.arange(N)
elev = 0.9*np.sin(2*np.pi*2*s/N) + 0.5*np.sin(2*np.pi*5*s/N + 1.0) \
     + 0.3*np.sin(2*np.pi*9*s/N + 2.0)
rise = max(elev[(s+d) % N].max() - 0 for d in [0]) # placeholder
worst = max((elev[(s+d) % N] - elev).max() for d in range(1, 120))
print(f'elevation range {elev.min():.2f}..{elev.max():.2f}, worst rise ahead {worst:.2f} m')
bank = np.clip(curv*180.0, -0.16, 0.16)             # radians of road roll

def P3(i, lat, up=0.0):
    """world point at position i (wraps), lateral offset (+right), height."""
    i %= N
    b = bank[i]
    x = cen[i, 0] + norm_r[i, 0]*lat
    z = cen[i, 1] + norm_r[i, 1]*lat
    y = elev[i] + lat*math.sin(b) + up          # +curv (left turn) -> right side up
    return (x, y, z)

tris = []   # (seg, colour, 9 floats)
LOD = dict(far=None, lod=255, maxd=255)
def quad(sg, col, a, b, c, d):
    t = (col, LOD['far'] if LOD['far'] is not None else col, LOD['lod'], LOD['maxd'])
    tris.append((sg, t, a + b + c))
    tris.append((sg, t, a + c + d))
def tri(sg, col, v):
    t = (col, LOD['far'] if LOD['far'] is not None else col, LOD['lod'], LOD['maxd'])
    tris.append((sg, t, v))

# ---------------------------------------------------------------- road mesh
LANES = [-HALF_W, -6.75, -2.45, -2.2, 2.2, 2.45, 6.75, HALF_W]
for i in range(N):
    j = i + 1
    dash = (i % 9) < 3
    panel = C_ROAD
    for k in range(len(LANES)-1):
        a, b = LANES[k], LANES[k+1]
        if k in (0, 6): col = C_WHITE                       # edge lines
        elif k in (2, 4): col = C_WHITE if dash else panel  # dashed lanes
        else: col = panel
        LOD.update(far=C_WHITE if k in (2, 4) else None, lod=22)
        quad(i, col, P3(i, a), P3(i, b), P3(j, b), P3(j, a))
    # barriers: inner face + top, stripes alternate every 6 m
    stripe = C_BAR_B
    for side in (-1, 1):
        x0, x1 = side*HALF_W, side*(HALF_W+0.35)
        h = 0.9
        LOD.update(far=C_BAR_A, lod=30)
        quad(i, stripe, P3(i, x0), P3(j, x0), P3(j, x0, h), P3(i, x0, h))
        LOD.update(far=None, lod=255)
        quad(i, C_WHITE if side < 0 else C_YELLOW,
             P3(i, x0, h), P3(j, x0, h), P3(j, x1, h), P3(i, x1, h))
    # ground skirt just outside the barrier (gives the edge a shadow line)
    for side in (-1, 1):
        a, b = side*(HALF_W+0.35), side*(HALF_W+4.0)
        quad(i, C_GROUND2, P3(i, a), P3(i, b, -0.02), P3(j, b, -0.02), P3(j, a))

# start/finish: marked by a pair of gate towers beside the road -- any band
# across the road floods the tile stream as it passes under the camera
# start gantry posts (short, under the eye line)
# boost pads: (position, lateral centre)
PADS = [(180, -3.8), (420, 3.8), (700, 0.0), (980, -3.8), (1270, 3.8),
        (1540, -3.8), (1800, 0.0)]
PAD_LEN, PAD_HW = 8, 1.5
for (p, lat) in PADS:
    for i in range(p, p + PAD_LEN):
        quad(i, C_BOOST2, P3(i, lat-PAD_HW, 0.01), P3(i, lat+PAD_HW, 0.01),
             P3(i+1, lat+PAD_HW, 0.01), P3(i+1, lat-PAD_HW, 0.01))
    for c in range(0, PAD_LEN, 3):      # chevrons pointing forward
        i = p + c
        tri(i, C_BOOST, P3(i, lat-PAD_HW+0.2, 0.02) +
                     P3(i+2, lat, 0.02) + P3(i+1, lat, 0.02))
        tri(i, C_BOOST, P3(i, lat+PAD_HW-0.2, 0.02) +
                     P3(i+1, lat, 0.02) + P3(i+2, lat, 0.02))

def box(sg, i, lat, w, d, h, top, side1, side2):
    """axis aligned to the track frame at position i."""
    tx, tz = tang[i % N]; rx, rz = norm_r[i % N]
    base = elev[i % N]
    cx, cz = cen[i % N, 0] + rx*lat, cen[i % N, 1] + rz*lat
    def pt(u, v, y):
        return (cx + rx*u + tx*v, base + y, cz + rz*u + tz*v)
    u0, u1, v0, v1 = -w/2, w/2, -d/2, d/2
    quad(sg, side1, pt(u0, v0, 0), pt(u1, v0, 0), pt(u1, v0, h), pt(u0, v0, h))  # back (facing camera)
    quad(sg, side2, pt(u0, v0, 0), pt(u0, v0, h), pt(u0, v1, h), pt(u0, v1, 0))  # left
    quad(sg, side2, pt(u1, v0, 0), pt(u1, v1, 0), pt(u1, v1, h), pt(u1, v0, h))  # right
    quad(sg, side1, pt(u0, v1, 0), pt(u0, v1, h), pt(u1, v1, h), pt(u1, v1, 0))  # front
    quad(sg, top, pt(u0, v0, h), pt(u1, v0, h), pt(u1, v1, h), pt(u0, v1, h))

LOD.update(far=None, lod=255, maxd=70)
for side in (-1, 1):
    box(0, 0, side*9.5, 1.4, 1.4, 2.7, C_WHITE, C_YELLOW, C_BAR_A)
# pylons every 20 m on both sides
for i in range(10, N, 20):
    for side in (-1, 1):
        box(i, i, side*9.0, 0.6, 0.6, 2.5, C_YELLOW, C_PYLON, C_BLD_DARK)

# low neon blocks out in the field
rng = np.random.default_rng(7)
for i in range(30, N, 23):
    side = 1 if rng.random() < 0.5 else -1
    lat = side*rng.uniform(16, 40)
    # keep clear of other parts of the circuit
    pt = cen[i] + norm_r[i]*lat
    if np.min(np.linalg.norm(cen - pt, axis=1)) < 14:
        continue
    w, d, h = rng.uniform(4, 10), rng.uniform(4, 12), rng.uniform(1.0, 2.6)
    box(i, i, lat, w, d, h, C_BLD, C_BLD_DARK, C_PYLON if rng.random() < .3 else C_BLD_DARK)

LOD.update(far=None, lod=255, maxd=255)
print(f'{len(tris)} triangles')
with open(os.path.join(OUT, 'track_tris.bin'), 'wb') as f:
    f.write(struct.pack('<I', len(tris)))
    for sg, col, v in tris:
        f.write(struct.pack('<H4B9f', sg % N, *col, *v))

# ---------------------------------------------------------------- cameras
cams = []
yaws = []
for i in range(N):
    c = P3(i, 0)
    t = P3(i + SHIP_D, 0)
    yaws.append(math.atan2(t[2]-c[2], t[0]-c[0]))
yaws = np.unwrap(np.array(yaws))
print(f'camera yaw over a lap: {math.degrees(yaws[-1]-yaws[0]):.1f} deg')
# hardware h-scroll that turns camera yaw into a pure translation of the
# cylindrical image: one full turn = 1024 px = 4 x 256, so the lap closes.
hscroll = [int(round(-FOCAL*(yaws[i]-yaws[0]))) & 0xFF for i in range(N)]
for i in range(N):
    c = P3(i, 0)
    cams.append((c[0], elev[i] + CAM_H, c[2], float(yaws[i])))
with open(os.path.join(OUT, 'track_cams.bin'), 'wb') as f:
    f.write(struct.pack('<I', N))
    for i, cm in enumerate(cams):
        f.write(struct.pack('<4fi', *cm, hscroll[i]))

def project(cam, p):
    cx, cy, cz, yaw = cam
    fx, fz = math.cos(yaw), math.sin(yaw)
    rx, rz = fz, -fx
    dx, dy, dz = p[0]-cx, p[1]-cy, p[2]-cz
    X = dx*rx + dz*rz; Z = dx*fx + dz*fz; Y = dy
    if Z < 0.5: return None
    r = math.hypot(X, Z)
    return (128 + FOCAL*math.atan2(X, Z), -FOCAL*Y/r, r)

# ---------------------------------------------------------------- sidecar
side = bytearray()
for i in range(N):
    rec = bytearray(128)
    for k, d in enumerate(SAMPLE_D):
        pr = project(cams[i], P3(i + d, 0))
        pr2 = project(cams[i], P3(i + d, 1.0))
        if pr is None:
            x, y, sc = -999, 255, 0
        else:
            x = int(round(pr[0])); y = int(round(pr[1]))
            sc = int(round(math.hypot(pr2[0]-pr[0], pr2[1]-pr[1]) * 4))
        x = max(-32000, min(32000, x))
        y = max(-128, min(255, y)) & 0xFF if y >= 0 else 0
        sc = max(0, min(255, sc))
        struct.pack_into('<hBB', rec, 8 + k*4, x, y, sc)
    side += rec
open(os.path.join(OUT, 'sidecar.bin'), 'wb').write(side)
pr = [project(cams[i], P3(i+SHIP_D, 0)) for i in range(N)]
ys = [p[1] for p in pr]; xs_ = [p[0] for p in pr]
print(f'ship spot: x {min(xs_):.1f}..{max(xs_):.1f}  y {min(ys):.1f}..{max(ys):.1f}')

# ---------------------------------------------------------------- C tables
# curvature at each position, s8 in units of 1/2048 rad/m
cq = np.clip(np.round(curv*2048), -127, 127).astype(int)
sky = [(-h) & 0xFF for h in hscroll]   # VDP register value: scene moves right on a left turn
with open(os.path.join(GEN, 'track_tables.h'), 'w') as f:
    f.write('/* generated by tools/track.py */\n#ifndef TRACK_TABLES_H\n#define TRACK_TABLES_H\n')
    f.write(f'#define TRACK_LEN {N}\n#define SHIP_D {SHIP_D}\n#define NSAMPLES {len(SAMPLE_D)}\n')
    f.write(f'#define NPADS {len(PADS)}\n#define PAD_LEN {PAD_LEN}\n')
    f.write('extern const signed char track_curv[TRACK_LEN];\n'
            'extern const unsigned char track_scroll[TRACK_LEN];\n'
            'extern const unsigned int pad_pos[NPADS];\n'
            'extern const signed int pad_lat[NPADS];\n'
            'extern const unsigned char sample_d[NSAMPLES];\n'
            'extern const unsigned int sample_inv[NSAMPLES];\n'
            'extern const unsigned char d_k[112];\nextern const unsigned char d_t[112];\n'
            'extern const unsigned char pad_zone[256];\n#endif\n')
with open(os.path.join(GEN, 'track_tables.c'), 'w') as f:
    f.write('/* generated by tools/track.py */\n#include "track_tables.h"\n')
    def arr(name, typ, vals):
        f.write(f'const {typ} {name}[] = {{\n')
        for i in range(0, len(vals), 16):
            f.write('  ' + ','.join(str(v) for v in vals[i:i+16]) + ',\n')
        f.write('};\n')
    arr('track_curv', 'signed char', list(cq))
    arr('track_scroll', 'unsigned char', sky)
    arr('pad_pos', 'unsigned int', [p for p, _ in PADS])
    arr('pad_lat', 'signed int', [int(l*16) for _, l in PADS])   # 1/16 m
    arr('sample_d', 'unsigned char', SAMPLE_D)
    inv = [int(256/(SAMPLE_D[k+1]-SAMPLE_D[k])) if k+1 < len(SAMPLE_D) else 0
           for k in range(len(SAMPLE_D))]
    arr('sample_inv', 'unsigned int', inv)
    dk, dt = [], []
    for d in range(112):
        k = 0
        while k + 1 < len(SAMPLE_D) and SAMPLE_D[k+1] <= d: k += 1
        if d < SAMPLE_D[0] or k + 1 >= len(SAMPLE_D): dk.append(0); dt.append(0); continue
        dk.append(k); dt.append(int((d - SAMPLE_D[k]) * 16 // (SAMPLE_D[k+1] - SAMPLE_D[k])))
    arr('d_k', 'unsigned char', dk); arr('d_t', 'unsigned char', dt)
    pz = [0]*256
    for n, (p, _) in enumerate(PADS):
        for i in range(p, p + PAD_LEN): pz[(i % N) >> 3] = n + 1
    arr('pad_zone', 'unsigned char', pz)
print('curvature q range', cq.min(), cq.max())

# ---------------------------------------------------------------- top view
try:
    from PIL import Image, ImageDraw
    mn = cen.min(0) - 20; mx = cen.max(0) + 20
    sc = 600 / max(mx - mn)
    im = Image.new('RGB', (int((mx-mn)[0]*sc), int((mx-mn)[1]*sc)), (20, 20, 40))
    dr = ImageDraw.Draw(im)
    pts = [((p[0]-mn[0])*sc, im.height - (p[1]-mn[1])*sc) for p in cen]
    dr.line(pts + pts[:1], fill=(200, 200, 200), width=5)
    for p, _ in PADS:
        q = pts[p]; dr.ellipse([q[0]-4, q[1]-4, q[0]+4, q[1]+4], fill=(0, 255, 255))
    q = pts[0]; dr.ellipse([q[0]-6, q[1]-6, q[0]+6, q[1]+6], fill=(255, 0, 0))
    im.save(os.path.join(OUT, 'track_top.png'))
except ImportError:
    pass
