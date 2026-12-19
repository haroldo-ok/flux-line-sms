#!/usr/bin/env python3
"""Replay the track stream straight from the ROM bytes exactly as
src/trackstream.c does (start snapshot, then N steps), render the window, and
compare it with a screenshot's window rows.
usage: romcheck.py rom.sms shot.ppm nsteps"""
import re, sys
import numpy as np
from PIL import Image
sys.path.insert(0, 'tools'); from pal import BG, rgb8
rom = open(sys.argv[1], 'rb').read()
shot = np.array(Image.open(sys.argv[2]).convert('RGB'))
nsteps = int(sys.argv[3])
hdr = open('gen/video_data.h').read()
D = lambda n: int(re.search(rf'#define {n}\s+(\d+)', hdr).group(1))
NC, S0, B0, WY = D('VID_CELLS'), D('VID_SLOT0'), D('DATA_BANK0'), D('WIN_TILE_Y')
SB, STB, STO = D('SNAP_BANK'), D('STREAM_BANK'), D('STREAM_OFS')
u16 = lambda b, a: rom[b*16384 + a - 0x8000] | rom[b*16384 + a - 0x8000 + 1] << 8
u8 = lambda b, a: rom[b*16384 + a - 0x8000]
vram = {}
def tile_bytes(t):
    o = (B0 + (t >> 9)) * 16384 + (t & 511) * 32
    return rom[o:o+32]
for s in range(NC):
    t = u16(SB, 0x8000 + 2*s)
    if t != 0xFFFF: vram[S0 + s] = tile_bytes(t)
nt = [u16(SB, 0x8000 + 2*NC + 2*c) for c in range(NC)]
bank, ofs = STB, STO
for _ in range(nsteps):
    if u8(bank, ofs) == 0xFF: bank += 1; ofs = 0x8000
    ln = u8(bank, ofs); rec = rom[bank*16384 + ofs + 1 - 0x8000: bank*16384 + ofs + 1 - 0x8000 + ln]
    ofs += ln + 1
    n = rec[0]; i = 1
    for _ in range(n):
        slot = rec[i] | rec[i+1] << 8; t = rec[i+2] | rec[i+3] << 8; i += 4
        vram[slot] = tile_bytes(t)
    cell = 0
    while True:
        sk, ct = rec[i], rec[i+1]; i += 2
        if sk == 255 and ct == 0: cell += 254; continue
        if sk == 0 and ct == 0: break
        cell += sk
        for _ in range(ct):
            nt[cell] = rec[i] | rec[i+1] << 8; i += 2; cell += 1
lut = np.array([rgb8(c) for c in BG], np.uint8)
img = np.zeros((88, 256, 3), np.uint8)
for c, e in enumerate(nt):
    t = vram[e & 0x1FF]
    a = np.array([[sum(((t[y*4+p] >> (7-x)) & 1) << p for p in range(4)) for x in range(8)] for y in range(8)])
    if e & 0x200: a = a[:, ::-1]
    if e & 0x400: a = a[::-1, :]
    ty, tx = divmod(c, 32)
    img[ty*8:ty*8+8, tx*8:tx*8+8] = lut[a]
win = shot[WY*8:WY*8+88]
diff = (win != img).any(2)
print(f'window pixels differing from ROM replay: {diff.sum()} of {diff.size} ({100*diff.mean():.2f}%)')
out = np.vstack([win, img, (diff[..., None] * np.array([255, 0, 0])).astype(np.uint8)])
Image.fromarray(out).resize((512, out.shape[0]*2), Image.NEAREST).save('shots/romcheck.png')
