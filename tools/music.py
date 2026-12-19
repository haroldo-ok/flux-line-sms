#!/usr/bin/env python3
"""FLUXLINE music: original songs written as step patterns, compiled to
compact per-channel streams for the PSG player in src/main.c.

Channels: 0 lead, 1 bass, 2 harmony (menus only -- in a race ch2 is the
engine), 3 noise drums.

Stream bytes:  <note 0..95> <dur>   play a note for dur steps
               0x60 <dur>           rest
               0x61..0x64 <dur>     drum: kick, snare, hat, open hat
               0xFF                 loop back to the start
A step is one 16th note; each song sets frames-per-step (its tempo).
"""
import os, sys

GEN = sys.argv[1] if len(sys.argv) > 1 else 'gen'
NAMES = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}

def nn(s):
    """'A4' 'C#5' 'Bb3' -> MIDI number"""
    n = NAMES[s[0]]; i = 1
    while s[i] in '#b':
        n += 1 if s[i] == '#' else -1; i += 1
    return n + 12 * (int(s[i:]) + 1)

def parse(text, unit=1):
    """tokens: note, '-' rest, '.' hold; each token = `unit` steps.
    '|' is decoration. Returns [(note or None, steps)]."""
    ev = []
    for tok in text.replace('|', ' ').split():
        if tok == '.':
            n, d = ev[-1]; ev[-1] = (n, d + unit)
        elif tok == '-':
            ev.append((None, unit))
        else:
            ev.append((nn(tok), unit))
    return ev

def drums(pattern, bars):
    """pattern: 16 chars per bar: k snare s, h hat, o open hat, '.' nothing"""
    ev = []
    for _ in range(bars):
        for ch in pattern:
            if ch == '.':
                if ev and ev[-1][0] in (None, 'r'): ev[-1] = (ev[-1][0], ev[-1][1] + 1)
                else: ev.append(('r', 1))
            else:
                ev.append(({'k': 'K', 's': 'S', 'h': 'H', 'o': 'O'}[ch], 1))
    return ev

def chord_notes(sym):
    """'Em' 'C' 'Dmaj7' 'Bm7' 'Gm7' 'A' -> (root midi in octave 2, intervals)"""
    root = sym[0] + (sym[1] if len(sym) > 1 and sym[1] in '#b' else '')
    q = sym[len(root):]
    r = nn(root + '2')
    iv = {'': [0, 4, 7], 'm': [0, 3, 7], 'maj7': [0, 4, 7, 11], 'm7': [0, 3, 7, 10],
          '7': [0, 4, 7, 10], '6': [0, 4, 7, 9], 'dim': [0, 3, 6]}[q]
    return r, iv

def bass_line(chords, pattern):
    """pattern: 16 entries per bar of interval offsets from the root, '-' rest, '.' hold"""
    ev = []
    for c in chords:
        r, _ = chord_notes(c)
        for p in pattern:
            if p == '.': n, d = ev[-1]; ev[-1] = (n, d + 1)
            elif p == '-': ev.append((None, 1))
            else: ev.append((r + int(p), 1))
    return ev

def arp(chords, order, octave, steps_per_note=1):
    """order: list of chord-tone indexes (wrapping up an octave), 16/steps per bar"""
    ev = []
    for c in chords:
        r, iv = chord_notes(c)
        base = r + 12 * (octave - 2)
        for k in range(16 // steps_per_note):
            idx = order[k % len(order)]
            o, i = divmod(idx, len(iv))
            ev.append((base + iv[i] + 12 * o, steps_per_note))
    return ev

def pad(chords, tone_idx, octave):
    """one sustained chord tone per bar"""
    ev = []
    for c in chords:
        r, iv = chord_notes(c)
        ev.append((r + 12 * (octave - 2) + iv[tone_idx % len(iv)], 16))
    return ev

def total(ev): return sum(d for _, d in ev)

# ======================================================================= songs
SONGS = []

def song(name, tempo, lead, bass, harm, drm, ins):
    L = total(bass)
    for nm, ch in (('lead', lead), ('harm', harm), ('drums', drm)):
        if ch: assert total(ch) == L, f'{name} {nm}: {total(ch)} steps vs bass {L}'
    SONGS.append(dict(name=name, tempo=tempo, ch=[lead, bass, harm, drm], ins=ins, steps=L))

# --- TITLE / MENUS: "Afterglow" -- A minor, unhurried synthwave -------------
ch = ['Am', 'Am', 'F', 'G', 'Am', 'Am', 'C', 'E']
mel = parse("""A5 - G5 E5 - E5 G5 A5 | C6 - B5 G5 - E5 D5 E5 |
               F5 - E5 C5 - C5 D5 E5 | D5 - B4 G#4 - B4 D5 E5 |
               A5 - G5 E5 - E5 G5 A5 | C6 - B5 G5 - E5 D5 E5 |
               E5 - G5 C6 . B5 G5 E5 | G#5 . . . B5 . . .""", 2)
song('AFTERGLOW', 7,
     lead=arp(ch, [0, 1, 2, 1, 0, 1, 2, 3, 3, 2, 1, 2, 3, 4, 3, 2], 4) + mel,
     bass=bass_line(ch * 2, ['0', '12', '0', '-'] * 4),
     harm=pad(ch * 2, 1, 4),
     drm=drums('k...h...k.k.h...', 8) + drums('k.h.s.h.k.h.s.hh', 8),
     ins=[(2, 2, 10), (3, 4, 9), (8, 6, 12)])

# --- NEON CAUSEWAY: "Night Circuit" -- E minor, driving, 150 bpm -------------
chA = ['Em', 'Em', 'C', 'C', 'G', 'G', 'D', 'D']
chB = ['Em', 'Em', 'C', 'C', 'Am', 'Am', 'B', 'B']
mel = parse("""B5 . G5 . E5 . G5 A5 | B5 . . A5 G5 . F#5 . |
               E5 . . . G5 . C6 . | B5 . A5 . G5 . . . |
               A5 . C6 . E6 . D6 C6 | B5 . A5 . G5 . E5 . |
               D#5 . F#5 . B5 . A5 . | G5 . F#5 . D#5 . B4 .""", 2)
song('NIGHT CIRCUIT', 6,
     lead=arp(chA, [0, 1, 2, 3, 2, 1], 5) + mel,
     bass=bass_line(chA + chB, ['0', '-', '12', '-'] * 4),
     harm=None,
     drm=drums('k.h.s.h.k.h.s.h.', 7) + drums('k.h.s.h.k.h.s.ss', 1) +
         drums('k.h.s.h.k.hks.h.', 7) + drums('k.s.s.s.ssssssss', 1),
     ins=[(2, 2, 9), (2, 3, 8), (15, 1, 15)])

# --- SOLAR RIFT: "Mirage Run" -- E Phrygian dominant, snake-charmer drive ----
chA = ['E', 'E', 'F', 'E', 'E', 'E', 'Dm', 'E']
chB = ['E', 'F', 'G', 'F', 'E', 'F', 'E', 'E']
melA = parse("""E5 . F5 . G#5 . A5 . | G#5 . F5 . E5 . . . |
                A5 . G#5 . F5 . E5 . | F5 . E5 . D5 . E5 . |
                B5 . C6 . B5 . A5 . | G#5 . A5 . G#5 . F5 . |
                F5 . E5 . D5 . F5 . | E5 . . . - . - .""", 2)
runs = []
for c in chB:                          # fast scale runs from each chord root
    r, _ = chord_notes(c)
    deg = [0, 1, 4, 5, 7, 8, 10, 12]  # phrygian dominant on the root
    seq = deg + deg[-2:0:-1] + [0, 0]
    runs += [(r + 36 + d, 1) for d in seq[:16]]
song('MIRAGE RUN', 6,
     lead=melA + runs,
     bass=bass_line(chA + chB, ['0', '0', '12', '0', '1', '0', '0', '7'] * 2),
     harm=None,
     drm=drums('k..k..k.s..k.hh.', 7) + drums('k..k..k.s.s.ssss', 1) +
         drums('k..k..k.s..k.hh.', 7) + drums('s.s.s.s.ssssssss', 1),
     ins=[(2, 2, 10), (3, 3, 8), (15, 1, 15)])

# --- GLACIER SPIRE: "Ice Cathedral" -- D major 7ths, glassy bells, 112 bpm ---
chA = ['Dmaj7', 'Dmaj7', 'Bm7', 'Bm7', 'Gmaj7', 'Gmaj7', 'A6', 'A6']
chB = ['Dmaj7', 'Dmaj7', 'Bm7', 'Bm7', 'Gmaj7', 'Gmaj7', 'Em', 'A']
mel = parse("""F#5 . . . . . A5 . | C#6 . . . A5 . . . |
               B5 . . . . . F#5 . | A5 . . . . . . . |
               G5 . . . B5 . D6 . | F#6 . . . E6 . D6 . |
               E6 . . . . . . . | C#6 . . . . . - .""", 2)
song('ICE CATHEDRAL', 8,
     lead=arp(chA, [0, 1, 2, 3, 4, 3, 2, 1], 5) + mel,
     bass=bass_line(chA + chB, ['0', '.', '.', '.', '.', '.', '.', '-',
                                '7', '.', '.', '.', '12', '.', '.', '-']),
     harm=None,
     drm=drums('k...h...h.k.h...', 8) + drums('k...h.h.s...h.h.', 8),
     ins=[(1, 1, 12), (4, 6, 9), (15, 1, 15)])

# --- VERDANT HELIX: "Canopy Funk" -- G minor, syncopated funk ---------------
chA = ['Gm7', 'Gm7', 'Bb', 'C', 'Gm7', 'Gm7', 'Eb', 'D']
chB = ['Gm7', 'Gm7', 'Bb', 'C', 'Eb', 'F', 'D', 'D']
stabs = []
for c in chA:                          # off-beat chord stabs
    r, iv = chord_notes(c)
    hi = r + 36
    for k in range(8):
        stabs += [(None, 1), (hi + iv[1 + (k & 1)], 1)]
mel = parse("""G5 . Bb5 . C6 . Bb5 G5 | F5 . G5 . - . D5 . |
               F5 . F5 G5 Bb5 . G5 . | C6 . . . Bb5 . G5 . |
               G5 . Bb5 . Eb6 . D6 C6 | D6 . C6 . A5 . F5 . |
               F#5 . A5 . C6 . A5 . | D6 . . . - . - .""", 2)
song('CANOPY FUNK', 6,
     lead=stabs + mel,
     bass=bass_line(chA + chB, ['0', '-', '-', '0', '-', '-', '12', '-',
                                '10', '-', '0', '-', '3', '-', '5', '7']),
     harm=None,
     drm=drums('k.h.s.hkh.k.s.hs', 7) + drums('k.h.s.hkh.s.ssss', 1) +
         drums('k.h.s.hkh.k.s.hs', 7) + drums('k.k.s.k.sssssss.', 1),
     ins=[(2, 1, 11), (2, 2, 8), (15, 1, 15)])

# ======================================================================= emit
DRUM = {'K': 0x61, 'S': 0x62, 'H': 0x63, 'O': 0x64}
def compile_ch(ev):
    out = bytearray()
    for n, d in ev:
        while d > 0:
            dd = min(d, 255); d -= dd
            if n is None or n == 'r': out += bytes((0x60, dd))
            elif isinstance(n, str): out += bytes((DRUM[n], dd)); n = 'r'
            else:
                assert 0 <= n < 96, n
                out += bytes((n, dd))
    out.append(0xFF)
    return bytes(out)

total_bytes = 0
with open(os.path.join(GEN, 'music.c'), 'w') as f:
    f.write('/* generated by tools/music.py */\n#include "music.h"\n')
    for i, s in enumerate(SONGS):
        for c, ev in enumerate(s['ch']):
            if not ev: continue
            b = compile_ch(ev); total_bytes += len(b)
            f.write(f'static const unsigned char s{i}c{c}[{len(b)}] = {{' + ','.join(str(x) for x in b) + '};\n')
    f.write('const Song songs[NSONGS] = {\n')
    for i, s in enumerate(SONGS):
        chs = ', '.join(f's{i}c{c}' if ev else '0' for c, ev in enumerate(s['ch']))
        ins = ', '.join('{%d, %d, %d}' % t for t in s['ins'])
        f.write(f'  {{ {s["tempo"]}, {{ {chs} }}, {{ {ins} }} }},   /* {s["name"]} */\n')
    f.write('};\n')
    f.write('const char *const song_name[NSONGS] = {' + ','.join(f'"{s["name"]}"' for s in SONGS) + '};\n')
with open(os.path.join(GEN, 'music.h'), 'w') as f:
    f.write('/* generated by tools/music.py */\n#ifndef MUSIC_H\n#define MUSIC_H\n')
    f.write(f'#define NSONGS {len(SONGS)}\n#define SONG_MENU 0\n#define SONG_TRACK0 1\n')
    f.write('typedef struct {\n  unsigned char tempo;               /* frames per 16th step */\n'
            '  const unsigned char *ch[4];         /* lead, bass, harmony, drums (0 = unused) */\n'
            '  unsigned char ins[3][3];            /* per tone channel: start atten, frames per decay step, floor */\n'
            '} Song;\n')
    f.write('extern const Song songs[NSONGS];\nextern const char *const song_name[NSONGS];\n#endif\n')
for s in SONGS:
    secs = s['steps'] * s['tempo'] / 60
    print(f"{s['name']:15s} {s['steps'] // 16:2d} bars, {60 * 60 / (s['tempo'] * 4):.0f} bpm, loop {secs:.1f} s")
print(f'{len(SONGS)} songs, {total_bytes} bytes of note data')
