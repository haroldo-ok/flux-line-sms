#!/usr/bin/env python3
"""Render an smstest `psglog` (lines: "<frame> <byte hex>") to a WAV file with
a small SN76489 model (NTSC clock, 2 dB volume steps, 16-bit noise LFSR).
usage: psg2wav.py log.txt out.wav [first_frame] [nframes]"""
import sys, wave
import numpy as np

CLOCK, RATE, FPS = 3579545, 44100, 60
log = [(int(a), int(b, 16)) for a, b in (l.split() for l in open(sys.argv[1]) if l.strip())]
f0 = int(sys.argv[3]) if len(sys.argv) > 3 else log[0][0]
nfr = int(sys.argv[4]) if len(sys.argv) > 4 else log[-1][0] - f0 + 1
vol = [0.0] * 4
VOLTAB = [10 ** (-2 * i / 20) for i in range(15)] + [0.0]
tone = [1, 1, 1]; att = [15, 15, 15, 15]; noise_ctl = 0; latch = 0
phase = [0.0] * 3; nphase = 0.0; lfsr = 0x8000; nout = 0
out = np.zeros(nfr * RATE // FPS, np.float32)
spf = RATE / FPS
idx = 0
k = 0
while k < len(log) and log[k][0] < f0: k += 1
# replay register state before the window
for fr, b in log[:k]:
    if b & 0x80:
        latch = (b >> 4) & 7; d = b & 15
        ch = latch >> 1
        if latch & 1: att[ch] = d
        elif ch < 3: tone[ch] = (tone[ch] & 0x3F0) | d
        else: noise_ctl = d; lfsr = 0x8000
    else:
        ch = latch >> 1
        if not (latch & 1) and ch < 3: tone[ch] = (tone[ch] & 15) | ((b & 0x3F) << 4)
for f in range(nfr):
    while k < len(log) and log[k][0] == f0 + f:
        b = log[k][1]; k += 1
        if b & 0x80:
            latch = (b >> 4) & 7; d = b & 15
            ch = latch >> 1
            if latch & 1: att[ch] = d
            elif ch < 3: tone[ch] = (tone[ch] & 0x3F0) | d
            else: noise_ctl = d; lfsr = 0x8000
        else:
            ch = latch >> 1
            if not (latch & 1) and ch < 3: tone[ch] = (tone[ch] & 15) | ((b & 0x3F) << 4)
    n0, n1 = int(f * spf), int((f + 1) * spf)
    n = n1 - n0
    buf = np.zeros(n, np.float32)
    for c in range(3):
        if att[c] == 15 or tone[c] < 2: continue
        hz = CLOCK / (32 * tone[c])
        t = phase[c] + np.arange(n) * hz / RATE
        buf += VOLTAB[att[c]] * np.where((t % 1.0) < 0.5, 1.0, -1.0)
        phase[c] = (phase[c] + n * hz / RATE) % 1.0
    if att[3] < 15:
        r = noise_ctl & 3
        nhz = (CLOCK / (32 * [16, 32, 64][r])) if r < 3 else (CLOCK / (32 * max(tone[2], 1)))
        white = noise_ctl & 4
        s = np.zeros(n, np.float32)
        for i in range(n):
            nphase += nhz / RATE
            while nphase >= 1.0:
                nphase -= 1.0
                bit = ((lfsr & 1) ^ ((lfsr >> 3) & 1)) if white else (lfsr & 1)
                lfsr = (lfsr >> 1) | (bit << 15)
                nout = lfsr & 1
            s[i] = 1.0 if nout else -1.0
        buf += VOLTAB[att[3]] * s
    out[n0:n1] = buf
out *= 0.22
pcm = (np.clip(out, -1, 1) * 32000).astype(np.int16)
with wave.open(sys.argv[2], 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE); w.writeframes(pcm.tobytes())
print(f'{sys.argv[2]}: {len(pcm) / RATE:.1f} s')
