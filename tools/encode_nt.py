#!/usr/bin/env python3
"""FLUXLINE track-stream encoder v2: VRAM tile cache + nametable rewrites.

v1 gave every screen cell a private VRAM slot, so *any* change cost a full
32-byte tile upload (~800 cycles) and only ~20 fitted per frame. Here the 352
slots are a cache shared by all cells:

  * tiles are canonicalised under H/V flip (the nametable flip bits undo it),
  * a cell whose new tile is already somewhere in VRAM costs only a 2-byte
    nametable write (~40 cycles) -- plain road, ground, barrier faces and
    mirrored edges are almost always cached,
  * genuinely new tiles are uploaded into slots no cell currently shows
    (least-recently-used first), so an upload is never visible half-done.

Each step spends a cycle budget, greedily fixing the cells with the most
wrong pixels per cycle (older errors first). The stream is linear and
forward-only: it covers the whole race from the grid (3 laps + run-out), so
there is no loop-closure problem, and the runtime just walks a cursor.

Stream layout (16 KiB banks, a step never straddles a bank):
    step := <len u8> <n_up u8> n_up*(<slot u16> <tile u16>)
            runs*(<skip u8> <count u8> count*<nt entry u16>) <0> <0>
            (skip 255,count 0 = advance 254 cells)
    0xFF as <len> = continue at the start of the next bank
    start snapshot: VID_CELLS*<slot tile u16> + VID_CELLS*<nt entry u16>

usage: encode_nt.py frames.bin START NSTEPS outdir [--budget 18000] [--dump i,j]
"""
import argparse, os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))

BANK = 16384
ap = argparse.ArgumentParser()
ap.add_argument('frames'); ap.add_argument('start', type=int); ap.add_argument('nsteps', type=int)
ap.add_argument('out')
ap.add_argument('--w', type=int, default=256); ap.add_argument('--h', type=int, default=88)
ap.add_argument('--n', type=int, default=2048)
ap.add_argument('--tile-y', type=int, default=11)
ap.add_argument('--slot0', type=int, default=96)
ap.add_argument('--data-bank0', type=int, default=2)
ap.add_argument('--budget', type=int, default=18000)
ap.add_argument('--dump', default='')
a = ap.parse_args()

W, H, N = a.w, a.h, a.n
TW, TH = W // 8, H // 8
NC = TW * TH
NSLOT = 448 - a.slot0
C_UP, C_CELL, C_RUN, C_BASE = 800, 44, 150, 700      # cycle model (VBlank, fast path)
MAXSTEP = 250

fr = np.fromfile(a.frames, np.uint8)[:N*W*H].reshape(N, TH, 8, TW, 8)
pix = np.ascontiguousarray(fr.transpose(0, 1, 3, 2, 4)).reshape(N, NC, 8, 8)
# flip-canonical form: hash every variant with the same random weights, keep the min
var = np.stack([pix, pix[..., ::-1], pix[..., ::-1, :], pix[..., ::-1, ::-1]], 2)   # N,NC,4,8,8
rng = np.random.default_rng(1)
wts = rng.integers(1, 2**62, size=64, dtype=np.uint64)
hv = (var.reshape(N, NC, 4, 64).astype(np.uint64) * wts).sum(-1)                    # wraps mod 2^64
flip = hv.argmin(-1).astype(np.uint8)                                              # N,NC
canon = np.take_along_axis(var.reshape(N, NC, 4, 64), flip[..., None, None].astype(np.int64), 2)[:, :, 0]
uniq, inv = np.unique(canon.reshape(-1, 64), axis=0, return_inverse=True)
tid = inv.reshape(N, NC).astype(np.int32)
pix = pix.reshape(N, NC, 64)
print(f'{N} frames: {len(uniq)} flip-canonical tiles (vs per-cell private tiles)')
FLIPBITS = np.array([0, 0x200, 0x400, 0x600])

def flipped(t64, f):
    a2 = t64.reshape(8, 8)
    if f & 1: a2 = a2[:, ::-1]
    if f & 2: a2 = a2[::-1, :]
    return a2.reshape(64)

# ---------------------------------------------------------------- state
seq = [(a.start + i) % N for i in range(a.nsteps)]
f0 = seq[0]
slot_tile = np.full(NSLOT, -1, np.int64)
lastuse = np.zeros(NSLOT, np.int64)
tile_slot = {}
nt_slot = np.zeros(NC, np.int64)
nt_flip = np.zeros(NC, np.int64)
for c in range(NC):
    t = int(tid[f0, c])
    if t not in tile_slot:
        s = len(tile_slot); assert s < NSLOT
        tile_slot[t] = s; slot_tile[s] = t
    nt_slot[c] = tile_slot[t]; nt_flip[c] = flip[f0, c]
shown = pix[f0].copy()
snap = (slot_tile.copy(), nt_slot.copy(), nt_flip.copy())
AGE = np.zeros(NC, np.int64)
ROWW = np.repeat(np.linspace(1.0, 1.7, TH), TW)

steps, raw_ups, used_tiles = [], [], set(int(t) for t in slot_tile if t >= 0)
err_total = 0; n_up_tot = 0; n_nt_tot = 0; worst = 0
dumps = {}
want = set(int(x) for x in a.dump.split(',')) if a.dump else set()
for i in range(1, a.nsteps):
    f = seq[i]
    target = pix[f]
    err = (shown != target).sum(1)
    cand = np.nonzero(err)[0]
    AGE[err == 0] = 0
    AGE[cand] += 1
    refs = np.bincount(nt_slot, minlength=NSLOT)
    free = [s for s in np.argsort(lastuse, kind='stable') if refs[s] == 0]
    pri = err[cand] * ROWW[cand] * (1 + 0.35 * AGE[cand])
    cost_est = np.array([C_CELL if int(tid[f, c]) in tile_slot else C_UP + C_CELL for c in cand])
    order = cand[np.argsort(-(pri / cost_est), kind='stable')]
    budget = a.budget - C_BASE
    ups, chg, newmap = [], [], {}
    reserved = set()
    fi = 0
    for c in order:
        t = int(tid[f, c])
        if t in tile_slot: cost = C_CELL
        elif t in newmap: cost = C_CELL
        else:
            while fi < len(free) and int(free[fi]) in reserved: fi += 1
            if fi >= len(free): continue
            cost = C_UP + C_CELL
        cost += C_RUN // 3                       # amortised run overhead
        if cost > budget: continue
        if len(chg) * 2 + len(ups) * 4 + 40 > MAXSTEP: break
        budget -= cost
        if t in tile_slot: reserved.add(tile_slot[t])
        if t not in tile_slot and t not in newmap:
            s = int(free[fi]); fi += 1
            old = int(slot_tile[s])
            if old >= 0: tile_slot.pop(old, None)
            newmap[t] = s
            ups.append((s, t))
        chg.append(c)
    for s, t in ups:
        slot_tile[s] = t; tile_slot[t] = s; used_tiles.add(t)
    chg.sort()
    for c in chg:
        t = int(tid[f, c])
        nt_slot[c] = tile_slot[t]; nt_flip[c] = flip[f, c]
        shown[c] = target[c]
        AGE[c] = 0
    lastuse[nt_slot] = i
    # emit (tile ids are remapped to the used-tile dictionary at pack time)
    buf = bytearray([len(ups)])
    for s, t in ups: buf += struct.pack('<HH', a.slot0 + s, 0)
    raw_ups.append([t for _, t in ups])
    k = 0; cursor = 0
    while k < len(chg):
        j = k
        while j + 1 < len(chg) and chg[j+1] == chg[j] + 1 and j - k + 1 < 120: j += 1
        skip = chg[k] - cursor
        while skip >= 255: buf += bytes((255, 0)); skip -= 254
        buf += bytes((skip, j - k + 1))
        for q in range(k, j + 1):
            c = chg[q]
            buf += struct.pack('<H', (a.slot0 + int(nt_slot[c])) | int(FLIPBITS[nt_flip[c]]))
        cursor = chg[j] + 1; k = j + 1
    buf += bytes((0, 0))
    assert len(buf) <= MAXSTEP, len(buf)
    steps.append(bytes(buf))
    e = int((shown != target).sum()); err_total += e; worst = max(worst, e)
    n_up_tot += len(ups); n_nt_tot += len(chg)
    if i in want:
        dumps[i] = (target.copy(), shown.copy())

print(f'{a.nsteps} steps: mean {n_up_tot/(a.nsteps-1):.1f} uploads + {n_nt_tot/(a.nsteps-1):.1f} nametable cells per step')
print(f'pixel error vs ideal: mean {100*err_total/((a.nsteps-1)*NC*64):.2f}%  worst frame {100*worst/(NC*64):.2f}%')

# ---------------------------------------------------------------- pack
used = sorted(used_tiles)
remap = {t: k for k, t in enumerate(used)}
def planar(t64):
    out = bytearray()
    for y in range(8):
        b = [0, 0, 0, 0]
        for x in range(8):
            v = int(t64[y*8+x]) & 15
            for p in range(4):
                if v & (1 << p): b[p] |= 0x80 >> x
        out += bytes(b)
    return bytes(out)
# rewrite tile ids in steps/snapshot through remap
def remap_step(b, ts):
    b = bytearray(b)
    for u, t in enumerate(ts):
        o = 1 + u*4 + 2
        b[o:o+2] = struct.pack('<H', remap[t])
    return bytes(b)
assert len(used) <= 65535, len(used)
steps = [remap_step(st, ts) for st, ts in zip(steps, raw_ups)]
tiledata = b''.join(planar(uniq[t]) for t in used)
banks = [bytearray(tiledata[k:k+BANK]) for k in range(0, len(tiledata), BANK)]
ntb = len(banks)
banks.append(bytearray())
snap_bank = a.data_bank0 + len(banks) - 1
snap_bytes = b''.join(struct.pack('<H', remap[int(t)] if t >= 0 else 0xFFFF) for t in snap[0]) + \
             b''.join(struct.pack('<H', (a.slot0 + int(s)) | int(FLIPBITS[fl])) for s, fl in zip(snap[1], snap[2]))
banks[-1] += snap_bytes
stream_bank = None
for st in steps:
    rec = bytes([len(st)]) + st
    if len(banks[-1]) + len(rec) + 1 > BANK:
        banks[-1] += b'\xff'
        banks.append(bytearray())
    if stream_bank is None:
        stream_bank, stream_ofs = a.data_bank0 + len(banks) - 1, 0x8000 + len(banks[-1])
    banks[-1] += rec
banks[-1] += b'\xff'
blob = b''.join(bytes(b) + b'\0' * (BANK - len(b)) for b in banks)
print(f'{len(used)} tiles used ({len(tiledata)//1024} KB, {ntb} banks); stream {sum(len(s)+1 for s in steps)//1024} KB; '
      f'blob {len(blob)//1024} KB ({len(blob)//BANK} banks)')
os.makedirs(a.out, exist_ok=True)
open(os.path.join(a.out, 'video_blob.bin'), 'wb').write(blob)
with open(os.path.join(a.out, 'video_data.h'), 'w') as fh:
    fh.write('/* generated by tools/encode_nt.py */\n#ifndef VIDEO_DATA_H\n#define VIDEO_DATA_H\n')
    for k, v in [('VID_CELLS', NC), ('VID_TW', TW), ('VID_TH', TH), ('VID_STEPS', a.nsteps),
                 ('VID_START', a.start), ('VID_SLOT0', a.slot0), ('WIN_TILE_Y', a.tile_y),
                 ('DATA_BANK0', a.data_bank0), ('SNAP_BANK', snap_bank),
                 ('STREAM_BANK', stream_bank), ('STREAM_OFS', stream_ofs), ('VID_MAXSTEP', MAXSTEP)]:
        fh.write(f'#define {k:<12} {v}\n')
    fh.write('#endif\n')

if dumps:
    from PIL import Image
    from pal import BG, rgb8
    lut = np.array([rgb8(c) for c in BG], np.uint8)
    rows = []
    for i in sorted(dumps):
        t, s = dumps[i]
        im = lambda p: p.reshape(TH, TW, 8, 8).transpose(0, 2, 1, 3).reshape(H, W)
        rows.append(np.hstack([im(t), im(s)]))
    img = lut[np.vstack(rows)]
    Image.fromarray(img).resize((img.shape[1]*2, img.shape[0]*2), Image.NEAREST).save(os.path.join(a.out, 'dump.png'))
