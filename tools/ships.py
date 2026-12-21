"""FLUXLINE ship model + offline renderer -> sprite images.

The hover-craft is an original design (twin-pontoon wedge with a dorsal
canopy and tail fins), built as 3D polygons and rendered with the same
cylindrical camera the track uses, so its perspective matches the road it is
drawn on. Supersampled 4x and resolved by majority vote to pure palette
indices.
"""
import math
import numpy as np

FOCAL = 1024 / (2 * math.pi)
CAM_H = 3.0
HOVER = 0.30

# sprite palette slots
T, BLACK, DGREY, LGREY, WHITE = 0, 1, 2, 3, 4
LIVERIES = {               # (dark, light)
    'player': (5, 6),
    'opp1': (7, 8),
    'opp2': (9, 10),
    'opp3': (11, 12),
}
GLOW, CANOPY, ACCENT2 = 13, 14, 15
SPR_PAL = [(0, 0, 0), (0, 0, 0), (1, 1, 1), (2, 2, 2), (3, 3, 3),
           (2, 0, 0), (3, 1, 0),      # player: crimson / orange-red
           (2, 2, 0), (3, 3, 0),      # rival 1: gold
           (0, 0, 2), (0, 2, 3),      # rival 2: azure
           (0, 1, 0), (1, 3, 0),      # rival 3: lime
           (0, 3, 3), (1, 1, 3), (3, 0, 3)]


def prism(zb, rb, zf, rf, mats):
    """rb/rf = (x0, x1, y0, y1) cross-section rectangles at z back / z front.
    mats = dict face -> material name."""
    x0, x1, y0, y1 = rb; X0, X1, Y0, Y1 = rf
    b = [(x0, y0, zb), (x1, y0, zb), (x1, y1, zb), (x0, y1, zb)]
    f = [(X0, Y0, zf), (X1, Y0, zf), (X1, Y1, zf), (X0, Y1, zf)]
    faces = {
        'top':    (b[3], b[2], f[2], f[3]),
        'bottom': (b[0], f[0], f[1], b[1]),
        'left':   (b[0], b[3], f[3], f[0]),
        'right':  (b[1], f[1], f[2], b[2]),
        'back':   (b[0], b[1], b[2], b[3]),
        'front':  (f[0], f[3], f[2], f[1]),
    }
    out = []
    for k, q in faces.items():
        m = mats.get(k, mats.get('*'))
        if m is None:
            continue
        out.append((q[0], q[1], q[2], m)); out.append((q[0], q[2], q[3], m))
    return out


def ship_mesh():
    tris = []
    # central fuselage, then nose
    tris += prism(-1.5, (-0.45, 0.45, 0.05, 0.55), 1.1, (-0.32, 0.32, 0.08, 0.42),
                  {'*': 'main', 'bottom': 'dark'})
    tris += prism(-1.52, (-0.2, 0.2, 0.15, 0.35), -1.5, (-0.2, 0.2, 0.15, 0.35),
                  {'back': 'glow'})
    tris += prism(1.1, (-0.32, 0.32, 0.08, 0.42), 2.3, (-0.05, 0.05, 0.14, 0.2),
                  {'*': 'main', 'bottom': 'dark', 'top': 'accent'})
    # canopy
    tris += prism(-0.3, (-0.22, 0.22, 0.5, 0.66), 0.9, (-0.12, 0.12, 0.42, 0.46),
                  {'*': 'canopy'})
    for s in (-1, 1):
        cx = 0.85 * s
        # pontoon
        tris += prism(-1.6, (cx-0.24, cx+0.24, 0.0, 0.4), 1.4, (cx-0.14, cx+0.14, 0.05, 0.28),
                      {'*': 'main', 'bottom': 'dark',
                       'top': 'accent2'})
        tris += prism(-1.62, (cx-0.12, cx+0.12, 0.1, 0.28), -1.6, (cx-0.12, cx+0.12, 0.1, 0.28),
                      {'back': 'glow'})
        tris += prism(1.4, (cx-0.14, cx+0.14, 0.05, 0.28), 2.0, (cx-0.03, cx+0.03, 0.12, 0.16),
                      {'*': 'main', 'bottom': 'dark'})
        # wing plate
        a, b = sorted((0.3*s, 0.66*s))
        tris += prism(-1.2, (a, b, 0.18, 0.27), 0.7, (a, b, 0.2, 0.25),
                      {'*': 'accent', 'bottom': 'dark'})
        # tail fin (thin, swept)
        tris += prism(-1.6, (cx-0.04, cx+0.04, 0.4, 0.8), -0.7, (cx-0.04, cx+0.04, 0.4, 0.45),
                      {'*': 'main', 'top': 'accent'})
    # rear spoiler between the fins
    tris += prism(-1.6, (-0.85, 0.85, 0.7, 0.78), -1.3, (-0.85, 0.85, 0.71, 0.76),
                  {'*': 'accent'})
    k = SCALE
    return [(tuple(v*k for v in a), tuple(v*k for v in b), tuple(v*k for v in c), m)
            for (a, b, c, m) in tris]

SCALE = 0.62
PITCH = 0.24


def shade(mat, normal, livery):
    dark, light = LIVERIES[livery]
    L = np.array([-0.35, 0.85, 0.4]); L /= np.linalg.norm(L)
    lit = float(np.dot(normal, L))
    if mat == 'glow': return GLOW
    if mat == 'canopy': return CANOPY if lit > 0.3 else BLACK
    if mat == 'dark': return BLACK
    if mat == 'accent': return WHITE if lit > 0.45 else LGREY
    if mat == 'accent2': return LGREY if lit > 0.45 else DGREY
    return light if lit > 0.4 else dark


def render(livery, dist, roll=0.0, yaw=0.0, ss=4, canvas=(96, 64), shadow=True,
           outline=False, hover=None, cast=False):
    """Render one ship sitting on the road centre `dist` metres ahead of the
    camera. Returns (img uint8 HxW of palette idx, anchor (x,y)) where anchor
    is the canvas pixel of the road point under the ship centre.

    cast=True: the craft floats `hover` m up and casts a shadow on the road --
    a 50% checkerboard of black (the SMS has no transparency; a dither reads
    as a see-through shadow), kept out of the hull and its outline."""
    hv = HOVER if hover is None else hover
    W, H = canvas
    ax, ay = W // 2, H * 2 // 3            # anchor placement in the canvas
    Ws, Hs = W * ss, H * ss
    cbuf = np.zeros((Hs, Ws), np.uint8)
    zbuf = np.zeros((Hs, Ws), np.float32)
    road_y = -CAM_H
    # anchor screen position (cylindrical projection, as the game sees it)
    a_sy = -FOCAL * road_y / dist
    cr, sr = math.cos(roll), math.sin(roll)
    cy_, sy_ = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(PITCH), math.sin(PITCH)

    def xf(v):
        x, y, z = v
        y += hv
        # roll about the ship's long axis (around a pivot at hull mid height)
        y0 = y - 0.35
        x, y0 = x*cr - y0*sr, x*sr + y0*cr
        y = y0 + 0.35
        x, z = x*cy_ + z*sy_, -x*sy_ + z*cy_
        # artistic pitch: tip the deck toward the camera so the top reads
        y1 = y - 0.3
        y, z = y1*cp + z*sp + 0.3, -y1*sp + z*cp
        return np.array([x, y + road_y, z + dist])

    def proj(p):
        r = math.hypot(p[0], p[2])
        sx = FOCAL * math.atan2(p[0], p[2])
        sy = -FOCAL * p[1] / r
        return ((sx + ax) * ss, (sy - a_sy + ay) * ss, 1.0 / r)

    def fill(P, col):
        (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = P
        area = (x1-x0)*(y2-y0) - (x2-x0)*(y1-y0)
        if abs(area) < 1e-9: return
        minx, maxx = int(max(0, math.floor(min(x0, x1, x2)))), int(min(Ws-1, math.ceil(max(x0, x1, x2))))
        miny, maxy = int(max(0, math.floor(min(y0, y1, y2)))), int(min(Hs-1, math.ceil(max(y0, y1, y2))))
        if minx > maxx or miny > maxy: return
        ys, xs = np.mgrid[miny:maxy+1, minx:maxx+1]
        px, py = xs + 0.5, ys + 0.5
        w0 = ((x1-px)*(y2-py) - (x2-px)*(y1-py)) / area
        w1 = ((x2-px)*(y0-py) - (x0-px)*(y2-py)) / area
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        z = w0*z0 + w1*z1 + w2*z2
        sub_z = zbuf[miny:maxy+1, minx:maxx+1]
        sub_c = cbuf[miny:maxy+1, minx:maxx+1]
        m = inside & (z > sub_z)
        sub_z[m] = z[m]; sub_c[m] = col

    smask = np.zeros((Hs, Ws), bool)
    if cast:     # shadow footprint on the road (light from above, slightly left)
        sy_px = []
        for yy in range(Hs):
            pass
        pts = []
        for k in range(20):
            t = 2*math.pi*k/20
            px_ = 0.15 + 0.95*SCALE*math.cos(t)
            pz_ = 1.7*SCALE*math.sin(t)
            px_, pz_ = px_*cy_ + pz_*sy_, -px_*sy_ + pz_*cy_
            pts.append(proj(np.array([px_, road_y, dist + pz_])))
        from matplotlib.path import Path as _P
        poly = _P([(p[0], p[1]) for p in pts])
        ys, xs = np.mgrid[0:Hs, 0:Ws]
        smask = poly.contains_points(np.c_[xs.ravel() + 0.5, ys.ravel() + 0.5]).reshape(Hs, Ws)
    if shadow and not cast:   # soft-edged hover shadow on the road
        pts = []
        for k in range(16):
            t = 2*math.pi*k/16
            pts.append(np.array([0.8*SCALE*math.cos(t), road_y + 0.01, dist + 1.3*SCALE*math.sin(t) + 0.2]))
        c = np.array([0, road_y + 0.01, dist])
        for k in range(16):
            P = [proj(c), proj(pts[k]), proj(pts[(k+1) % 16])]
            P = [(p[0], p[1], 1e-6) for p in P]     # always behind the hull
            fill(P, BLACK)

    for (a, b, c, mat) in ship_mesh():
        A, B, C = xf(a), xf(b), xf(c)
        n = np.cross(B - A, C - A)
        ln = np.linalg.norm(n)
        if ln < 1e-12: continue
        n /= ln
        # back-face cull w.r.t. the camera at origin
        if np.dot(n, A) > 0: n = -n            # make normal face the camera
        # world-space-ish normal for lighting: undo camera offset only
        col = shade(mat, n, livery)
        fill([proj(A), proj(B), proj(C)], col)

    # resolve supersampling by majority vote with coverage threshold
    blk = cbuf.reshape(H, ss, W, ss).transpose(0, 2, 1, 3).reshape(H, W, ss*ss)
    out = np.zeros((H, W), np.uint8)
    for y in range(H):
        for x in range(W):
            s = blk[y, x]
            nz = s[s != 0]
            if len(nz) * 2 < len(s) - 1:
                continue
            vals, cnt = np.unique(nz, return_counts=True)
            out[y, x] = vals[np.argmax(cnt)]
    if outline:
        filled = out != 0
        edge = np.zeros_like(filled)
        edge[:, 1:] |= filled[:, :-1]; edge[:, :-1] |= filled[:, 1:]
        edge[1:, :] |= filled[:-1, :]
        out[edge & ~filled] = BLACK
    if cast:
        cov = smask.reshape(H, ss, W, ss).mean((1, 3)) >= 0.5
        yy, xx = np.mgrid[0:H, 0:W]
        out[cov & (out == 0) & (((xx + yy) & 1) == 0)] = BLACK
    return out, (ax, ay)


def crop(img, anchor, w, h, ax_in, ay_in):
    """cut a w x h box so that the anchor lands at (ax_in, ay_in) in it."""
    x0, y0 = anchor[0] - ax_in, anchor[1] - ay_in
    box = img[y0:y0+h, x0:x0+w]
    lost = int((img != 0).sum() - (box != 0).sum())
    return box.copy(), lost


def fit_anchor(img, anchor, w, h):
    """choose the in-sprite anchor that keeps the most of the ship."""
    best = None
    for ay_in in range(h + 4):
        for ax_in in range(w//2 - 2, w//2 + 3):
            box, lost = crop(img, anchor, w, h, ax_in, ay_in)
            if box.shape != (h, w): continue
            key = (lost, abs(ax_in - w//2))
            if best is None or key < best[0]:
                best = (key, ax_in, ay_in, box)
    return best[1], best[2], best[3], best[0][0]
