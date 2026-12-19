/* trackstream — runtime for tools/encode_nt.py's forward-only track stream.
 *
 * The 352 VRAM slots after VID_SLOT0 are a tile cache. Each step first
 * uploads the few genuinely new tiles into slots no cell is showing, then
 * rewrites runs of window nametable cells (2 bytes each, flip bits included).
 * Inside VBlank both go out unpaced; outside it a paced loop (28 cycles/byte)
 * keeps the writes safe during active display.
 */
#include "SMSlib.h"
#include "trackstream.h"

unsigned char ts_bank;
unsigned int  ts_ofs;
unsigned int  ts_step;
unsigned char sbuf[VID_MAXSTEP + 4];

/* display OFF: paint the starting state (all cached slots + window nametable) */
void ts_load_start(void)
{
    const unsigned int *p = (const unsigned int *)0x8000;
    unsigned int s, t;
    for (s = 0; s < VID_CELLS; s++) {
        SMS_mapROMBank(SNAP_BANK);
        t = p[s];
        if (t == 0xFFFF) continue;
        SMS_mapROMBank(DATA_BANK0 + (t >> 9));
        SMS_loadTiles((const void *)(0x8000 + ((t & 511) << 5)), VID_SLOT0 + s, 32);
    }
    SMS_mapROMBank(SNAP_BANK);
    SMS_setNextTileatXY(0, WIN_TILE_Y);
    for (s = 0; s < VID_CELLS; s++) SMS_setTile(p[VID_CELLS + s]);
    ts_bank = STREAM_BANK;
    ts_ofs = STREAM_OFS;
    ts_step = 0;
}

static void ts_apply_asm(void) __naked
{
    __asm
    ld   a, (_ts_bank)
    ld   (0xFFFF), a
    ld   hl, (_ts_ofs)
    ld   a, (hl)
    cp   #0xFF
    jr   nz, 70001$
    ld   a, (_ts_bank)
    inc  a
    ld   (_ts_bank), a
    ld   (0xFFFF), a
    ld   hl, #0x8000
    ld   a, (hl)
70001$:
    ; parse in place (no copy): advance the cursor past this record now,
    ; re-map the stream bank after every tile upload
    ld   e, a
    ld   d, #0
    inc  hl
    push hl
    add  hl, de
    ld   (_ts_ofs), hl
    pop  hl
    ; ---- tile uploads
    ld   a, (hl)
    inc  hl
    or   a
    jp   z, 70020$
    ld   b, a
70010$:
    push bc
    ld   e, (hl)
    inc  hl
    ld   d, (hl)
    inc  hl
    ld   c, (hl)
    inc  hl
    ld   a, (hl)
    inc  hl
    push hl
    ld   b, a
    srl  a
    add  a, #DATA_BANK0
    ld   (0xFFFF), a
    ex   de, hl
    add  hl, hl
    add  hl, hl
    add  hl, hl
    add  hl, hl
    add  hl, hl
    ld   a, l
    di
    out  (0xBF), a
    ld   a, h
    or   #0x40
    out  (0xBF), a
    ei
    ld   a, c
    rrca
    rrca
    rrca
    ld   c, a
    and  #0xE0
    ld   l, a
    ld   a, c
    and  #0x1F
    or   #0x80
    bit  0, b
    jr   z, 70011$
    or   #0x20
70011$:
    ld   h, a
    in   a, (0x7E)
    cp   #0xC0
    jr   c, 70012$
    cp   #0xFB
    jr   nc, 70012$
    ld   c, #0xBE
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    outi
    jr   70013$
70012$:
    ld   bc, #0x20BE
70014$:
    outi
    jr   nz, 70014$
70013$:
    ld   a, (_ts_bank)
    ld   (0xFFFF), a
    pop  hl
    pop  bc
    dec  b
    jp   nz, 70010$
    ; ---- nametable runs: <skip> <count> count*<entry u16>
70020$:
    ld   de, #0
70021$:
    ld   a, (hl)
    inc  hl
    ld   b, (hl)
    inc  hl
    cp   #255
    jr   nz, 70022$
    inc  b
    dec  b
    jr   nz, 70022$
    ld   a, e
    add  a, #254
    ld   e, a
    jr   nc, 70021$
    inc  d
    jr   70021$
70022$:
    ld   c, a
    or   b
    ret  z
    ld   a, e
    add  a, c
    ld   e, a
    jr   nc, 70023$
    inc  d
70023$:
    push hl
    ld   hl, #(0x3800 + WIN_TILE_Y * 64)
    add  hl, de
    add  hl, de
    ld   a, l
    di
    out  (0xBF), a
    ld   a, h
    or   #0x40
    out  (0xBF), a
    ei
    pop  hl
    ld   a, e
    add  a, b
    ld   e, a
    jr   nc, 70024$
    inc  d
70024$:
    sla  b
    ld   c, #0xBE
    in   a, (0x7E)
    cp   #0xC0
    jr   c, 70025$
    cp   #0xEC
    jr   nc, 70025$
    otir
    jp   70021$
70025$:
    outi
    jr   nz, 70025$
    jp   70021$
    __endasm;
}

void ts_apply(void)
{
    ts_apply_asm();
    ts_step++;
}
