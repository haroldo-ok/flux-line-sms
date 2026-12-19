#!/usr/bin/env python3
"""FLUXLINE piece-stream encoder (v3).

Encodes every track piece once; tracks just play pieces in any order.

VRAM model (same as v2): the slots from SLOT0 up form a tile cache shared by
all 640 window cells; tiles are flip-canonical; a cell whose tile is cached
costs a 2-byte nametable write, a new tile is uploaded into a slot nothing on
screen uses. Each step spends a fixed cycle budget on the worst cells first.

What makes pieces reusable: every piece begins on the identical view "J"
(see pieces.py). The tiles J needs are PINNED in fixed slots for the whole
race, and every piece's last step forces the nametable back to exactly J's.
So at every join the VRAM state is J (pinned slots + nametable), whatever
came before, and each piece's stream only ever references pinned slots or
slots it filled itself.

Stream format (16 KiB banks, a step never straddles a bank):
    step  := <len u16> <n_up u8> n_up*(<slot u16> <tile u16>)
             runs*(<skip u8> <count u8> count*<nt entry u16>) <0> <0>
             (skip 255,count 0 = advance 254 cells)
    len 0 = continue at the start of the next bank
    J     := <npin u16> npin*<tile u16>  VID_CELLS*<nt entry u16>
"""
import argparse, json, os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))

BANK = 16384
ap = argparse.ArgumentParser()
ap.add_argument('frames'); ap.add_argument('pieces_json'); ap.add_argument('out')
ap.add_argument('--slot0', type=int, default=76)
ap.add_argument('--tile-y', type=int, default=2)
ap.add_argument('--data-bank0', type=int, default=2)
ap.add_argument('--budget', type=int, default=15000)
ap.add_argument('--dump', default='')
a = ap.parse_args()

info = json.load(open(a.pieces_json))
W, H = 256, info['WIN_H']
TW, TH = W // 8, H // 8
NC = TW * TH
NSLOT = 448 - a.slot0
C_UP, C_CELL, C_RUN, C_BASE = 800, 44, 150, 700
MAXSTEP = 1600

nfr = sum(p['len'] for p in info['pieces'])
fr = np.fromfile(a.frames, np.uint8)[:nfr*W*H].reshape(nfr, TH, 8, TW, 8)
pix = np.ascontiguousarray(fr.transpose(0, 1, 3, 2, 4)).reshape(nfr, NC, 8, 8)
var = np.stack([pix, pix[..., ::-1], pix[..., ::-1, :], pix[..., ::-1, ::-1]], 2)
rng = np.random.default_rng(1)
wts = rng.integers(1, 2**62, size=64, dtype=np.uint64)
hv = (var.reshape(nfr, NC, 4, 64).astype(np.uint64) * wts).sum(-1)
flip = hv.argmin(-1).astype(np.uint8)
canon = np.take_along_axis(var.reshape(nfr, NC, 4, 64), flip[..., None, None].astype(np.int64), 2)[:, :, 0]
del var, hv
uniq, inv = np.unique(canon.reshape(-1, 64), axis=0, return_inverse=True)
tid = inv.reshape(nfr, NC).astype(np.int64)
pix = pix.reshape(nfr, NC, 64)
print(f'{nfr} piece frames, {NC} cells each: {len(uniq)} flip-canonical tiles')
FLIPBITS = np.array([0, 0x200, 0x400, 0x600])

# ---------------------------------------------------------------- J (junction state)
jf = info['pieces'][1]['frame0']
J_pix = pix[jf].copy()
J_tid, J_flip = tid[jf].copy(), flip[jf].copy()
pinned = []
for t in J_tid:
    if int(t) not in pinned: pinned.append(int(t))
NPIN = len(pinned)
pin_slot = {t: k for k, t in enumerate(pinned)}
J_slot = np.array([pin_slot[int(t)] for t in J_tid])
print(f'junction view J: {NPIN} pinned tiles, {NSLOT - NPIN} cache slots left')

ROWW = np.repeat(np.linspace(0.8, 1.7, TH), TW)
used_tiles = set(pinned)
streams = []
stats = []
dumps = {}
want = set(int(x) for x in a.dump.split(',')) if a.dump else set()

for pi, pc in enumerate(info['pieces']):
    f0, L = pc['frame0'], pc['len']
    slot_tile = np.full(NSLOT, -1, np.int64); slot_tile[:NPIN] = pinned
    tile_slot = dict(pin_slot)
    lastuse = np.zeros(NSLOT, np.int64)
    nt_slot, nt_flip = J_slot.copy(), J_flip.copy()
    shown = J_pix.copy()
    AGE = np.zeros(NC, np.int64)
    steps, raw_ups = [], []
    err_sum = 0
    for k in range(1, L + 1):
        final = (k == L)
        if final:
            target, ttid, tflip = J_pix, J_tid, J_flip
        else:
            f = f0 + k
            target, ttid, tflip = pix[f], tid[f], flip[f]
        err = (shown != target).sum(1)
        if final:
            # force exactly J's nametable (all J tiles are pinned: no uploads)
            chg = sorted(int(c) for c in np.nonzero((nt_slot != J_slot) | (nt_flip != J_flip))[0])
            ups = []
        else:
            cand = np.nonzero(err)[0]
            AGE[err == 0] = 0
            AGE[cand] += 1
            refs = np.bincount(nt_slot, minlength=NSLOT)
            free = [s for s in np.argsort(lastuse, kind='stable') if refs[s] == 0 and s >= NPIN]
            pri = err[cand] * ROWW[cand] * (1 + 0.35 * AGE[cand])
            cost_est = np.array([C_CELL if int(ttid[c]) in tile_slot else C_UP + C_CELL for c in cand]) if len(cand) else np.zeros(0)
            order = cand[np.argsort(-(pri / np.maximum(cost_est, 1)), kind='stable')] if len(cand) else []
            budget = a.budget - C_BASE
            ups, chg, newmap, reserved = [], [], {}, set()
            fi = 0
            for c in order:
                t = int(ttid[c])
                if t in tile_slot or t in newmap: cost = C_CELL
                else:
                    while fi < len(free) and int(free[fi]) in reserved: fi += 1
                    if fi >= len(free): continue
                    # uploads past what fits in VBlank fall back to the paced loop
                    cost = (C_UP if len(ups) < 15 else 1150) + C_CELL
                cost += C_RUN // 3
                if cost > budget: continue
                budget -= cost
                if t in tile_slot: reserved.add(tile_slot[t])
                if t not in tile_slot and t not in newmap:
                    s = int(free[fi]); fi += 1
                    old = int(slot_tile[s])
                    if old >= 0: tile_slot.pop(old, None)
                    newmap[t] = s; ups.append((s, t))
                chg.append(int(c))
            for s, t in ups:
                slot_tile[s] = t; tile_slot[t] = s; used_tiles.add(t)
            chg.sort()
        for c in chg:
            t = int(ttid[c])
            nt_slot[c] = tile_slot[t] if not final else J_slot[c]
            nt_flip[c] = tflip[c]
            shown[c] = target[c]
            AGE[c] = 0
        lastuse[nt_slot] = k
        # emit (tile ids remapped later)
        buf = bytearray([len(ups)])
        for s, t in ups: buf += struct.pack('<HH', a.slot0 + s, 0)
        raw_ups.append([t for _, t in ups])
        q = 0; cursor = 0
        while q < len(chg):
            j = q
            while j + 1 < len(chg) and chg[j+1] == chg[j] + 1 and j - q + 1 < 120: j += 1
            skip = chg[q] - cursor
            while skip >= 255: buf += bytes((255, 0)); skip -= 254
            buf += bytes((skip, j - q + 1))
            for z in range(q, j + 1):
                c = chg[z]
                buf += struct.pack('<H', (a.slot0 + int(nt_slot[c])) | int(FLIPBITS[nt_flip[c]]))
            cursor = chg[j] + 1; q = j + 1
        buf += bytes((0, 0))
        assert len(buf) <= MAXSTEP, len(buf)
        steps.append(bytes(buf))
        e = int((shown != target).sum()); err_sum += e
        if not final and (f0 + k) in want: dumps[f0 + k] = (target.copy(), shown.copy())
    assert np.array_equal(nt_slot, J_slot) and np.array_equal(shown, J_pix)
    streams.append((steps, raw_ups))
    stats.append((pc['kind'], L, 100 * err_sum / (L * NC * 64), len(steps[-1])))

for kind, L, e, last in stats:
    print(f'  {kind:10s} {L:3d} steps  error {e:4.2f}%  join step {last} B')

# ---------------------------------------------------------------- pack
used = sorted(used_tiles)
assert len(used) <= 65535, len(used)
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
tiledata = b''.join(planar(uniq[t]) for t in used)
banks = [bytearray(tiledata[k:k+BANK]) for k in range(0, len(tiledata), BANK)]
banks.append(bytearray())
J_bank = a.data_bank0 + len(banks) - 1
banks[-1] += struct.pack('<H', NPIN) + b''.join(struct.pack('<H', remap[t]) for t in pinned)
banks[-1] += b''.join(struct.pack('<H', (a.slot0 + int(s)) | int(FLIPBITS[fl])) for s, fl in zip(J_slot, J_flip))
piece_loc = []
for steps, raw in streams:
    first = None
    for st, ts in zip(steps, raw):
        st = bytearray(st)
        for u, t in enumerate(ts):
            st[1 + u*4 + 2: 1 + u*4 + 4] = struct.pack('<H', remap[t])
        rec = struct.pack('<H', len(st)) + bytes(st)
        if len(banks[-1]) + len(rec) + 2 > BANK:
            banks[-1] += b'\0\0'
            banks.append(bytearray())
        if first is None: first = (a.data_bank0 + len(banks) - 1, 0x8000 + len(banks[-1]))
        banks[-1] += rec
    piece_loc.append(first)
banks[-1] += b'\0\0'
blob = b''.join(bytes(b) + b'\0' * (BANK - len(b)) for b in banks)
nstream = sum(len(s) + 2 for st, _ in streams for s in st)
print(f'{len(used)} tiles ({len(tiledata)//1024} KB); stream {nstream//1024} KB; blob {len(blob)//1024} KB ({len(blob)//BANK} banks)')
os.makedirs(a.out, exist_ok=True)
open(os.path.join(a.out, 'video_blob.bin'), 'wb').write(blob)
with open(os.path.join(a.out, 'video_data.h'), 'w') as fh:
    fh.write('/* generated by tools/encode_pieces.py */\n#ifndef VIDEO_DATA_H\n#define VIDEO_DATA_H\n')
    for k, v in [('VID_CELLS', NC), ('VID_TW', TW), ('VID_TH', TH), ('VID_SLOT0', a.slot0),
                 ('WIN_TILE_Y', a.tile_y), ('DATA_BANK0', a.data_bank0), ('J_BANK', J_bank),
                 ('NPIECES', len(streams))]:
        fh.write(f'#define {k:<12} {v}\n')
    fh.write('extern const unsigned char piece_bank[NPIECES];\nextern const unsigned int piece_ofs[NPIECES];\n#endif\n')
with open(os.path.join(a.out, 'video_data.c'), 'w') as fh:
    fh.write('/* generated by tools/encode_pieces.py */\n#include "video_data.h"\n')
    fh.write('const unsigned char piece_bank[NPIECES] = {' + ','.join(str(b) for b, _ in piece_loc) + '};\n')
    fh.write('const unsigned int piece_ofs[NPIECES] = {' + ','.join('0x%04x' % o for _, o in piece_loc) + '};\n')

if dumps:
    from PIL import Image
    pal = info['tracks'][0]['pal']
    lut = np.array([[v * 85 for v in c] for c in pal], np.uint8)
    rows = []
    for i in sorted(dumps):
        t, s = dumps[i]
        im = lambda p: p.reshape(TH, TW, 8, 8).transpose(0, 2, 1, 3).reshape(H, W)
        rows.append(np.hstack([im(t), im(s)]))
    img = lut[np.vstack(rows)]
    Image.fromarray(img).save(os.path.join(a.out, 'dump.png'))
