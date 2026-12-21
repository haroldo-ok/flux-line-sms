#!/usr/bin/env python3
"""FLUXLINE asset builder.

  gen/assets.c/.h   race-screen VRAM tiles 0..95 (sprites, font, sky, mountains,
                    HUD bar), palettes, sprite anchors, full UI font
  out/title.bin     title-screen tiles + tilemap + palette (spliced into a ROM bank)
  out/*.png         previews
"""
import math, os, struct, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
sys.path.insert(0, os.path.dirname(__file__))
from pal import BG, sms_byte, rgb8
import ships
from ships import render, fit_anchor, SPR_PAL
from font import G, glyph

OUT, GEN = 'out', 'gen'
os.makedirs(OUT, exist_ok=True); os.makedirs(GEN, exist_ok=True)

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

def img_tiles(img):
    """HxW (multiples of 8) -> list of 64-lists, row-major"""
    h, w = img.shape
    return [list(img[ty*8:ty*8+8, tx*8:tx*8+8].reshape(64))
            for ty in range(h//8) for tx in range(w//8)]

tiles = [[0]*64]                       # slot 0: blank
consts = {}

# --------------------------------------------------------------- ship sprites
prev = []
def add_sprite(name, img):
    consts[f'SPR_{name}'] = len(tiles)
    tiles.extend(img_tiles(img))
    prev.append(img)

# player: three bank frames, 32x16
for k, roll in enumerate((0.38, 0.0, -0.38)):        # left, centre, right
    img, anc = render('player', 12, roll=roll, yaw=roll*0.25, outline=True, hover=0.8, cast=True)
    ax, ay, box, lost = fit_anchor(img, anc, 32, 24)
    add_sprite(f'PLAYER{k}', box)
consts['PLAYER_AX'], consts['PLAYER_AY'] = ax, ay

for o, lv in enumerate(('opp1', 'opp2', 'opp3')):
    for sz, (d, w, h) in enumerate(((16, 24, 24), (24, 16, 16), (38, 8, 8))):
        img, anc = render(lv, d, outline=(w > 16), hover=0.8, cast=(w > 8))
        ax, ay, box, lost = fit_anchor(img, anc, w, h)
        add_sprite(f'OPP{o}_{sz}', box)
        consts[f'OPP_AX{sz}'], consts[f'OPP_AY{sz}'] = ax, ay

# --------------------------------------------------------------- HUD font
HUD_CHARS = "0123456789LAPOSG!/:."
consts['FONT_HUD'] = len(tiles)
for ch in HUD_CHARS:
    tiles.append(glyph(ch, 1, 13))       # white, blue shadow, on black

# --------------------------------------------------------------- speed bar
consts['BAR0'] = len(tiles)
bar_e = [0]*64; bar_f = [0]*64; bar_b = [0]*64
for y in range(2, 6):
    for x in range(0, 7):
        bar_e[y*8+x] = 7 if y in (2, 5) else 0
        bar_f[y*8+x] = 12
        bar_b[y*8+x] = 14
tiles += [bar_e, bar_f, bar_b]

# --------------------------------------------------------------- weapons art
# sprite palette: 1 black 2 dgrey 3 lgrey 4 white 5 red 6 orange 8 yellow 13 cyan
def pix(rows, cmap):
    return np.array([[cmap[c] for c in r] for r in rows], np.uint8)
SPR_CM = {'.': 0, 'k': 1, 'd': 2, 'l': 3, 'w': 4, 'r': 5, 'o': 6, 'y': 8, 'c': 13}
missile = pix(["...kk...",
               "..kwlk..",
               "..klwk..",
               ".kdlldk.",
               ".kdwwdk.",
               "..kook..",
               "..kyyk..",
               "...yy..."], SPR_CM)
mine_a = pix(["..kkkk..",
              ".kddddk.",
              "kddrrddk",
              "kdryyrdk",
              "kdryyrdk",
              "kddrrddk",
              ".kddddk.",
              "..kkkk.."], SPR_CM)
mine_b = mine_a.copy(); mine_b[mine_b == 8] = 5; mine_b[mine_b == 5] = 5
def burst(r_out, r_in, n_spikes, seed):
    rng = np.random.default_rng(seed)
    img = np.zeros((16, 16), np.uint8)
    for y in range(16):
        for x in range(16):
            dx, dy = x - 7.5, y - 7.5
            d = math.hypot(dx, dy); a = math.atan2(dy, dx)
            edge = r_out * (0.75 + 0.25 * math.cos(n_spikes * a + seed)) + rng.uniform(-0.6, 0.6)
            if d < edge:
                img[y, x] = 4 if d < r_in * 0.5 else 8 if d < r_in else 6 if d < edge - 1.2 else 5
    return img
boom1 = burst(7.8, 5.0, 7, 1)
boom2 = burst(7.6, 2.5, 5, 3)
boom2[(boom2 == 4)] = 6
boom2[::2, ::2][boom2[::2, ::2] == 5] = 0          # breaking up
consts['SPR_MISSILE'] = len(tiles); tiles += img_tiles(missile)
consts['SPR_MINE'] = len(tiles); tiles += img_tiles(mine_a) + img_tiles(mine_b)
consts['SPR_BOOM'] = len(tiles); tiles += img_tiles(boom1) + img_tiles(boom2)
prev += [missile, mine_a, mine_b, boom1, boom2]
# HUD weapon icons, 16x8 BG tiles in the track palette's fixed roles:
# 0 black, 1 white, 9 barrier, 12 boost, 14 accent
BG_CM = {'.': 0, 'w': 1, 'b': 9, 'c': 12, 'a': 14}
icons = [
    ["................",   # missile
     "..aa............",
     ".aawwwwwwwwww...",
     "aaawwwwwwwwwwwb.",
     "aaawwwwwwwwwwwb.",
     ".aawwwwwwwwww...",
     "..aa............",
     "................"],
    ["................",   # mines x3
     ".bb...bb...bb...",
     "bwwb.bwwb.bwwb..",
     "bwab.bwab.bwab..",
     "bwwb.bwwb.bwwb..",
     ".bb...bb...bb...",
     "................",
     "................"],
    ["....aaaaaaa.....",   # shield
     "...a.......a....",
     "..a..wwwww..a...",
     "..a..w...w..a...",
     "..a..wwwww..a...",
     "...a.......a....",
     "....aaaaaaa.....",
     "................"],
    ["................",   # turbo
     ".c..c...c..c....",
     ".cc.cc..cc.cc...",
     ".ccccccccccccc..",
     ".cc.cc..cc.cc...",
     ".c..c...c..c....",
     "................",
     "................"]]
consts['HUD_ICON0'] = len(tiles)
for ic in icons:
    tiles += img_tiles(pix(ic, BG_CM))
NRACE = len(tiles)
assert NRACE <= 124, NRACE
consts['RACE_TILES'] = NRACE
print(f'race tiles used: {NRACE}/124')

# --------------------------------------------------------------- UI font (full)
UI_CHARS = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ!/:.-'\"#"
ui = [glyph(ch, 1, 13) for ch in UI_CHARS]
ui_y = [glyph(ch, 14, 11) for ch in UI_CHARS]          # yellow variant

# --------------------------------------------------------------- title screen
def title_image():
    S = lambda c: tuple(v for v in c)
    W, H = 256, 192
    img = np.zeros((H, W, 3), np.uint8)                   # SMS levels 0..3
    bands = [(0, 0, 1), (1, 0, 1), (1, 0, 2), (2, 0, 2), (2, 1, 3)]
    for y in range(112):
        k = min(4, int(y / 112 * 5 + ((x := 0) and 0)))
        img[y, :] = bands[k]
    # dithered seams between bands
    for k in range(1, 5):
        y0 = int(k * 112 / 5)
        for y in range(y0-2, y0+2):
            for x in range(W):
                if (x + y) % 2: img[y, x] = bands[k-1] if y < y0 else bands[k]
    # sun disc behind the horizon with scan slits
    cx, cy, r = 128, 112, 44
    for y in range(cy - r, cy):
        for x in range(cx - r, cx + r):
            if (x-cx)**2 + (y-cy)**2 < r*r:
                if y > cy - 26 and ((cy - y) % 6) < 2 + (cy - y) // 14: continue
                img[y, x] = (3, 2, 0) if y < cy - 22 else (3, 1, 0)
    # ground with perspective grid
    for y in range(112, H):
        img[y, :] = (0, 0, 1)
    for y in range(112, H):
        z = 18.0 / (y - 110)
        if (int(z * 10)) % 3 == 0 and y < 190: img[y, :] = (1, 0, 2)
    for k in range(-16, 17):
        for y in range(113, H):
            x = int(128 + k * 6 * (y - 111) / 2.2)
            if 0 <= x < W: img[y, x] = (2, 0, 2)
    # the ship, rendered big from its own 3D model
    sp, anc = render('player', 4.6, roll=0.12, yaw=2.45, ss=3, canvas=(176, 96), shadow=True)
    lut = np.array(SPR_PAL, np.uint8)
    oy, ox = 92, 40
    for y in range(sp.shape[0]):
        for x in range(sp.shape[1]):
            v = sp[y, x]
            if v and 0 <= oy + y - 30 < H:
                img[oy + y - 30, ox + x] = lut[v]
    # logo
    fpath = '/usr/share/fonts/truetype/google-fonts/ofl/archivoblack/ArchivoBlack-Regular.ttf'
    if not os.path.exists(fpath):
        import glob
        fpath = glob.glob('/usr/share/fonts/truetype/google-fonts/**/*rchivo*Black*.ttf', recursive=True)[0]
    font = ImageFont.truetype(fpath, 38)
    lay = Image.new('L', (300, 60), 0)
    ImageDraw.Draw(lay).text((8, 2), 'FLUXLINE', font=font, fill=255)
    a = np.array(lay) > 128
    # italic shear
    sh = np.zeros_like(a)
    for y in range(a.shape[0]):
        s = (a.shape[0] - y) // 4
        sh[y, s:] = a[y, :a.shape[1]-s]
    ys, xs = np.nonzero(sh)
    sh = sh[ys.min():ys.max()+1, xs.min():xs.max()+1]
    lh, lw = sh.shape
    lx, ly = (W - lw) // 2, 18
    out = np.zeros((lh + 4, lw + 4), bool); out[2:-2, 2:-2] = sh
    grow = out.copy()
    for dy in (-2, -1, 0, 1, 2):
        for dx in (-2, -1, 0, 1, 2):
            if abs(dx) + abs(dy) <= 3:
                grow |= np.roll(np.roll(out, dy, 0), dx, 1)
    for y in range(lh + 4):
        for x in range(lw + 4):
            X, Y = lx + x - 2, ly + y - 2
            if not (0 <= X < W and 0 <= Y < H): continue
            if out[y, x]:
                t = (y - 2) / lh
                img[Y, X] = (3, 3, 0) if t < 0.3 else (3, 2, 0) if t < 0.6 else (3, 1, 0)
                if t > 0.45 and t < 0.52: img[Y, X] = (3, 3, 3)
            elif grow[y, x]:
                img[Y, X] = (0, 0, 0)
    for X in range(lx - 6, lx + lw + 6):            # underline streak
        for Y in (ly + lh + 5, ly + lh + 6):
            img[Y, X] = (0, 3, 3) if Y == ly + lh + 5 else (0, 1, 3)
    return img

timg = title_image()
cols = sorted(set(map(tuple, timg.reshape(-1, 3))))
fixed = [(0, 0, 0), (3, 3, 3), (0, 1, 3), (0, 3, 3), (3, 3, 0), (2, 0, 0)]
for c in fixed:                                   # font colours must exist
    if c not in cols: cols.append(c)
order = fixed + [c for c in cols if c not in fixed]
assert len(order) <= 16, (len(order), order)
order += [(0, 0, 0)] * (16 - len(order))
cmap = {c: i for i, c in enumerate(order)}
tidx = np.zeros(timg.shape[:2], np.uint8)
for y in range(timg.shape[0]):
    for x in range(timg.shape[1]):
        tidx[y, x] = cmap[tuple(timg[y, x])]
Image.fromarray(np.array([rgb8(c) for c in order], np.uint8)[tidx]).resize((512, 384), Image.NEAREST).save(f'{OUT}/title.png')
# UI font on the title uses: white=1, shadow=2 (blue), yellow=4, yshadow=5
title_ui = [glyph(ch, 1, 2) for ch in UI_CHARS]
title_ui_y = [glyph(ch, 4, 5) for ch in UI_CHARS]
# dedupe title tiles (with H/V flip)
tt = img_tiles(tidx)
dic, tlist, tmap = {}, [], []
def flips(t):
    a = np.array(t).reshape(8, 8)
    return [(a, 0), (a[:, ::-1], 0x200), (a[::-1, :], 0x400), (a[::-1, ::-1], 0x600)]
for t in tt:
    hit = None
    for a, fl in flips(t):
        k = a.tobytes()
        if k in dic: hit = dic[k] | fl; break
    if hit is None:
        dic[np.array(t, np.uint8).reshape(8, 8).tobytes()] = len(tlist)
        hit = len(tlist); tlist.append(t)
    tmap.append(hit)
NUI = len(UI_CHARS)
TITLE_UI0 = len(tlist)
print(f'title tiles: {len(tlist)} + UI font {2*NUI} = {len(tlist)+2*NUI} (max 448)')
assert len(tlist) + 2*NUI <= 448
blob = bytearray()
blob += bytes(sms_byte(c) for c in order)              # 16: palette
blob += struct.pack('<H', len(tlist))                   # tile count
blob += struct.pack('<768H', *tmap)                     # tilemap
blob += b''.join(planar(t) for t in tlist)
blob += b''.join(planar(t) for t in title_ui + title_ui_y)
open(f'{OUT}/title.bin', 'wb').write(blob)
consts['TITLE_UI0'] = TITLE_UI0
consts['NUI'] = NUI
print(f'title blob {len(blob)} bytes')

# --------------------------------------------------------------- track thumbnails
# 64x40 previews cut from real pre-rendered piece frames, shown as sprites on
# the track-select screen with the sprite palette set to the track's palette
import json
pinfo = json.load(open(f'{OUT}/pieces.json'))
pfr = np.memmap(f'{OUT}/pframes.bin', np.uint8, 'r').reshape(-1, 160, 256)
THUMB_FRAME = {0: ('loop', 70), 1: ('corkscrew', 95), 2: ('loop', 100), 3: ('loop', 130)}
tb = bytearray()
for ti, t in enumerate(pinfo['tracks']):
    kind, k = THUMB_FRAME[ti]
    p = next(pp for pp in pinfo['pieces'] if pp['kind'] == kind)
    img = np.array(pfr[p['frame0'] + k])                    # 160x256
    small = np.zeros((40, 64), np.uint8)
    for y in range(40):
        for x in range(64):
            blk = img[y*4:y*4+4, x*4:x*4+4].reshape(-1)
            vals, cnt = np.unique(blk, return_counts=True)
            small[y, x] = vals[np.argmax(cnt)]
    small[small == 0] = 8          # index 0 is transparent for sprites
    # 1-pixel black frame drawn with a dark role colour
    small[0, :] = small[-1, :] = small[:, 0] = small[:, -1] = 7
    tb += bytes(sms_byte(c) for c in t['pal'])
    tb += b''.join(planar(tl) for tl in img_tiles(small))
    Image.fromarray(np.array([[v*85 for v in c] for c in t['pal']], np.uint8)[small]).resize((256, 160), Image.NEAREST).save(f'{OUT}/thumb{ti}.png')
open(f'{OUT}/thumbs.bin', 'wb').write(tb)
consts['THUMB_TILES'] = 40
consts['THUMB_STRIDE'] = 16 + 40 * 32
print(f'thumbnails: {len(tb)} bytes')

# --------------------------------------------------------------- write C
race_bytes = b''.join(planar(t) for t in tiles)
ui_bytes = b''.join(planar(t) for t in ui + ui_y)
def carr(name, data, per=16):
    s = f'const unsigned char {name}[{len(data)}] = {{\n'
    for i in range(0, len(data), per):
        s += '  ' + ','.join('0x%02x' % b for b in data[i:i+per]) + ',\n'
    return s + '};\n'
with open(f'{GEN}/assets.h', 'w') as f:
    f.write('/* generated by tools/assets.py */\n#ifndef ASSETS_H\n#define ASSETS_H\n')
    for k, v in consts.items(): f.write(f'#define {k} {v}\n')
    f.write(f'#define HUD_CHARS "{HUD_CHARS}"\n')
    f.write('#define UI_CHARS "' + UI_CHARS.replace('"', '\\"') + '"\n')
    f.write(f'#define RACE_TILES_BYTES {len(race_bytes)}\n')
    f.write('extern const unsigned char race_bg_pal[16];\nextern const unsigned char spr_pal[16];\n')
    f.write('#endif\n')
with open(f'{GEN}/assets.c', 'w') as f:
    f.write('/* generated by tools/assets.py */\n#include "assets.h"\n')
open('out/race_tiles.bin', 'wb').write(bytes(race_bytes))   # lives in the table bank
with open(f'{GEN}/assets.c', 'a') as f:
    f.write(carr('race_bg_pal', bytes(sms_byte(c) for c in BG)))
    f.write(carr('spr_pal', bytes(sms_byte(c) for c in SPR_PAL)))

# PSG period table for MIDI notes 0..95 (NTSC 3579545 Hz)
per = []
for n in range(96):
    f = 440.0 * 2 ** ((n - 69) / 12)
    per.append(max(1, min(1023, int(round(3579545 / (32 * f))))))
with open(f'{GEN}/assets.c', 'a') as f:
    f.write('const unsigned int note_period[96] = {' + ','.join(map(str, per)) + '};\n')
with open(f'{GEN}/assets.h', 'r+') as f:
    t = f.read().replace('#endif', 'extern const unsigned int note_period[96];\n#endif')
    f.seek(0); f.write(t); f.truncate()

# previews
lut = np.array([rgb8(c) for c in SPR_PAL], np.uint8); lut[0] = (70, 70, 70)
row = np.hstack([np.pad(lut[p], ((0, 24 - p.shape[0]), (1, 1), (0, 0))) for p in prev])
Image.fromarray(row).resize((row.shape[1]*6, row.shape[0]*6), Image.NEAREST).save(f'{OUT}/sprites.png')
open(f'{OUT}/bg_pal.bin', 'wb').write(bytes(sms_byte(c) for c in BG))
