#!/usr/bin/env python3
"""preview.py frames.bin idx,idx,... out.png [track#]  -- frames in a track's palette"""
import sys, json, numpy as np
from PIL import Image
W, H = 256, 160
d = np.fromfile(sys.argv[1], np.uint8)
idx = [int(x) for x in sys.argv[2].split(',')]
t = int(sys.argv[4]) if len(sys.argv) > 4 else 0
pal = json.load(open('out/pieces.json'))['tracks'][t]['pal']
lut = np.array([[v * 85 for v in c] for c in pal], np.uint8)
ims = [lut[d[i*W*H:(i+1)*W*H].reshape(H, W)] for i in idx]
cols = 2
rows = [np.hstack(ims[r:r+cols] + [np.zeros_like(ims[0])] * (cols - len(ims[r:r+cols]))) for r in range(0, len(ims), cols)]
Image.fromarray(np.vstack(rows)).save(sys.argv[3])
