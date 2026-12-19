import sys, numpy as np
from PIL import Image
sys.path.insert(0, 'tools'); from pal import BG, rgb8
fn, idxs, out = sys.argv[1], [int(x) for x in sys.argv[2].split(',')], sys.argv[3]
d = np.fromfile(fn, np.uint8); W, H = 256, 88
lut = np.array([rgb8(c) for c in BG], np.uint8)
ims = [lut[d[i*W*H:(i+1)*W*H].reshape(H, W)] for i in idxs]
im = np.vstack([np.vstack([x, np.zeros((4, W, 3), np.uint8)]) for x in ims])
Image.fromarray(im).resize((W*2, im.shape[0]*2), Image.NEAREST).save(out)
