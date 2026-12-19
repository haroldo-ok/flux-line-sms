#!/usr/bin/env python3
"""Replay a track's piece streams straight from the ROM bytes exactly as
src/trackstream.c does (junction state J, then piece after piece), render the
view window and diff it against an emulator screenshot.

usage: romcheck.py rom.sms shot.ppm track pieces_played pc_k
Also asserts that the replayed state is exactly J at every piece join."""
import json, re, sys
import numpy as np
from PIL import Image
rom = open(sys.argv[1], 'rb').read()
shot = np.array(Image.open(sys.argv[2]).convert('RGB'))
track, played, kk = int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
info = json.load(open('out/pieces.json'))
hdr = open('gen/video_data.h').read() + open('gen/banks.h').read()
D = lambda n: int(re.search(rf'#define {n}\s+(\d+)', hdr).group(1))
NC, B0, WY, JB = D('VID_CELLS'), D('DATA_BANK0'), D('WIN_TILE_Y'), D('J_BANK')
src = open('gen/video_data.c').read()
banks = [int(x) for x in re.search(r'piece_bank\[NPIECES\] = \{(.*?)\}', src).group(1).split(',')]
ofs = [int(x, 0) for x in re.search(r'piece_ofs\[NPIECES\] = \{(.*?)\}', src).group(1).split(',')]
S0 = int(re.search(r'--slot0 (\d+)', open('Makefile').read()).group(1))
at = lambda b, a: b * 16384 + a - 0x8000
u16 = lambda b, a: rom[at(b, a)] | rom[at(b, a) + 1] << 8
def tile_bytes(t):
    o = (B0 + (t >> 9)) * 16384 + (t & 511) * 32
    return rom[o:o+32]
vram = {}
npin = u16(JB, 0x8000)
for s in range(npin): vram[S0 + s] = tile_bytes(u16(JB, 0x8002 + 2*s))
Jnt = [u16(JB, 0x8002 + 2*npin + 2*c) for c in range(NC)]
nt = list(Jnt)
def run_piece(pid, nsteps):
    bank, o = banks[pid], ofs[pid]
    for _ in range(nsteps):
        ln = u16(bank, o)
        if ln == 0: bank += 1; o = 0x8000; ln = u16(bank, o)
        rec = rom[at(bank, o) + 2: at(bank, o) + 2 + ln]; o += 2 + ln
        n = rec[0]; i = 1
        for _ in range(n):
            vram[rec[i] | rec[i+1] << 8] = tile_bytes(rec[i+2] | rec[i+3] << 8); i += 4
        cell = 0
        while True:
            sk, ct = rec[i], rec[i+1]; i += 2
            if sk == 255 and ct == 0: cell += 254; continue
            if sk == 0 and ct == 0: break
            cell += sk
            for _ in range(ct):
                nt[cell] = rec[i] | rec[i+1] << 8; i += 2; cell += 1
ids = info['tracks'][track]['ids']
for p in range(played):
    pid = ids[p % len(ids)]
    run_piece(pid, info['pieces'][pid]['len'])
    assert nt == Jnt, f'piece {p} did not land on J'
    for s in range(npin): assert vram[S0 + s] == tile_bytes(u16(JB, 0x8002 + 2*s)), 'pinned slot clobbered'
run_piece(ids[played % len(ids)], kk)
pal = info['tracks'][track]['pal']
lut = np.array([[v * 85 for v in c] for c in pal], np.uint8)
H = NC // 32 * 8
img = np.zeros((H, 256, 3), np.uint8)
for c, e in enumerate(nt):
    t = vram[e & 0x1FF]
    a = np.array([[sum(((t[y*4+p] >> (7-x)) & 1) << p for p in range(4)) for x in range(8)] for y in range(8)])
    if e & 0x200: a = a[:, ::-1]
    if e & 0x400: a = a[::-1, :]
    ty, tx = divmod(c, 32)
    img[ty*8:ty*8+8, tx*8:tx*8+8] = lut[a]
win = shot[WY*8:WY*8+H]
diff = (win != img).any(2)
print(f'{played} pieces joined cleanly on J; window pixels differing from ROM replay: '
      f'{diff.sum()} of {diff.size} ({100*diff.mean():.2f}%)')
out = np.hstack([win, img, (diff[..., None] * np.array([255, 0, 0])).astype(np.uint8)])
Image.fromarray(out).save('shots/romcheck.png')
