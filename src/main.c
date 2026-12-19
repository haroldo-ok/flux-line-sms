/* ===========================================================================
 * FLUXLINE — an anti-gravity racer for the Sega Master System.
 *
 * Tracks are sequences of reusable PIECES (straights, curves, hairpins,
 * crests, loops, corkscrews). Each piece was built from 3D polygons and
 * pre-rendered once; its video streams from ROM into a VRAM tile cache plus
 * nametable rewrites (trackstream), stepped by the player's position along
 * the track -- the simulation drives the picture, never a clock. Every piece
 * starts and ends on the same junction view, so pieces play in any order.
 * Each track has its own palette. Ships are pre-rendered 3D models as
 * sprites, placed on the road through a per-frame "sidecar" projection table.
 *
 * Screen:  rows 0-1   HUD
 *          rows 2-21  the streamed 256x160 view (sky included: it rolls and
 *                     flips with the camera in loops and corkscrews)
 *          rows 22-23 speed bar
 * ========================================================================= */
#include <string.h>
#include "SMSlib.h"
#include "trackstream.h"
#include "game_data.h"
#include "music.h"
#include "assets.h"
#include "banks.h"

__sfr __at 0x7F PSGPort;
__sfr __at 0x7E VCounter;

#define NOPP      3
#define LAPS      3
#define WALL      (6 * 256 + 32)      /* lateral limit, 1/256 m */
#define MAXSPD    228                 /* 1/256 m per frame */
#define BOOSTSPD  255
#define WIN_Y     (WIN_TILE_Y * 8)    /* screen y of the video window */
#define PAD_LEN   8
#define MAXPADS   8

enum { ST_TITLE, ST_COUNTDOWN, ST_RACE, ST_FINISHED, ST_RESULTS, ST_SELECT };

/* ---- state (file-scope globals so the test harness can read them) ---- */
unsigned char game_state;
unsigned int  frame_no;
unsigned int  keys, keys_prev;

unsigned int  p_pos;          /* metres along the lap */
unsigned char p_frac;
unsigned int  p_speed;
int           p_lat, p_latv;  /* 1/256 m, + = right */
unsigned char p_lap;          /* laps started (0 = on the grid) */
unsigned char p_place;
unsigned char boost_timer, shake;
unsigned char wall_hits, boosts_taken;
unsigned char steer_frame;
unsigned char countdown;
unsigned int  state_timer;
unsigned char race_draw;

unsigned char t_sub, t_tenth, t_sec, t_min;     /* race clock */
unsigned int  lap_tenths, best_lap, race_tenths;

typedef struct {
    unsigned int  pos;
    unsigned char frac;
    unsigned char lap;
    unsigned int  speed;
    int           lat;
    unsigned char base;
    int           lane_off;
    unsigned char boost;
} Opp;
Opp opp[NOPP];

/* ---- the selected track, expanded into RAM at race start ---- */
unsigned char cur_track;
unsigned int  lap_len;
signed char   trk_curv[MAXLAP];               /* yaw curvature per metre (+ = left) */
unsigned char trk_padzone[(MAXLAP >> 3) + 2];   /* pad index+1 per 8 m */
unsigned int  trk_pad_pos[MAXPADS];
int           trk_pad_lat[MAXPADS];

/* ---- piece cursor: what the camera is showing ---- */
unsigned char pc_idx;         /* index into the track's piece list */
unsigned char pc_piece;       /* piece type being played */
unsigned char pc_k;           /* metre (frame) inside that piece */
unsigned int  cam_pos;        /* camera position along the lap (m) */
unsigned int  pieces_played;

/* sidecar record for the displayed frame: screen point of the centreline at
 * each sample distance, and the screen vector of 1 m to the right (x4) */
typedef struct { int x, y; signed char lx, ly; } Sample;


volatile unsigned int vbl_count;
static void frame_isr(void) { vbl_count++; }

/* ---------------------------------------------------------------- sound */
static void psg_tone(unsigned char ch, unsigned int period)
{
    PSGPort = 0x80 | (ch << 5) | (period & 0x0F);
    PSGPort = (period >> 4) & 0x3F;
}
static void psg_vol(unsigned char ch, unsigned char att)
{
    PSGPort = 0x90 | (ch << 5) | (att & 0x0F);
}

/* ---- music: data-driven 4-channel player (songs from tools/music.py) ----
 * ch0 lead, ch1 bass, ch2 harmony (only when the engine isn't using ch2),
 * ch3 noise drums (the noise SFX take priority over the drums). */
typedef struct { const unsigned char *p; unsigned char wait, att, dcnt; } MChan;
MChan mch[3];
const unsigned char *drum_p;
unsigned char drum_wait, drum_att, drum_dec;
const Song *cur_song;
unsigned char cur_song_id = 0xff;
unsigned char mus_on, mus_tick;
unsigned char sfx_noise, sfx_noise_att, sfx_beep;
unsigned int  snd_last_vbl;
unsigned char ch2_busy;            /* engine owns ch2 */
unsigned char mus_tempo, env_dec0, env_dec1, env_dec2, env_floor0, env_floor1, env_floor2;

static void sound_stop(void)
{
    psg_vol(0, 15); psg_vol(1, 15); psg_vol(2, 15); psg_vol(3, 15);
    mus_on = 0; sfx_noise = 0; sfx_beep = 0; cur_song_id = 0xff;
}

static void music_start(unsigned char id)
{
    unsigned char c;
    if (id == cur_song_id && mus_on) return;
    cur_song_id = id;
    cur_song = &songs[id];
    for (c = 0; c < 3; c++) {
        mch[c].p = cur_song->ch[c]; mch[c].wait = 1; mch[c].att = 15; mch[c].dcnt = 0;
        psg_vol(c, 15);
    }
    drum_p = cur_song->ch[3]; drum_wait = 1; drum_att = 15;
    mus_tempo = cur_song->tempo;
    env_dec0 = cur_song->ins[0][1]; env_floor0 = cur_song->ins[0][2];
    env_dec1 = cur_song->ins[1][1]; env_floor1 = cur_song->ins[1][2];
    env_dec2 = cur_song->ins[2][1]; env_floor2 = cur_song->ins[2][2];
    psg_vol(3, 15);
    mus_tick = 0;
    mus_on = 1;
}

/* one 16th-note step: advance every channel's stream */
static void music_step(void)
{
    unsigned char c, b;
    MChan *m = mch;
    for (c = 0; c < 3; c++, m++) {
        if (!m->p || --m->wait) continue;
        b = *m->p++;
        if (b == 0xFF) { m->p = cur_song->ch[c]; b = *m->p++; }
        m->wait = *m->p++;
        if (b < 0x60) {
            if (!(c == 0 && sfx_beep) && !(c == 2 && ch2_busy)) psg_tone(c, note_period[b]);
            m->att = cur_song->ins[c][0]; m->dcnt = 0;
        } else m->att = 15;                         /* rest */
    }
    if (drum_p && !--drum_wait) {
        b = *drum_p++;
        if (b == 0xFF) { drum_p = cur_song->ch[3]; b = *drum_p++; }
        drum_wait = *drum_p++;
        if (b >= 0x61 && b <= 0x64 && !sfx_noise) {
            static const unsigned char dmode[4] = { 0xE6, 0xE5, 0xE4, 0xE4 };   /* white noise, rate */
            static const unsigned char datt[4]  = { 1, 2, 7, 6 };
            static const unsigned char ddec[4]  = { 2, 1, 3, 1 };
            b -= 0x61;
            PSGPort = dmode[b];
            drum_att = datt[b]; drum_dec = ddec[b];
        }
    }
}

/* envelope parameters copied out of the song header (flat globals are
 * much cheaper than struct/pointer access in SDCC code) */
#define ENV(c) if (mch[c].att < env_floor##c && ++mch[c].dcnt >= env_dec##c) { mch[c].dcnt = 0; mch[c].att++; }
static void music_frame(void)
{
    if (++mus_tick >= mus_tempo) { mus_tick = 0; music_step(); }
    ENV(0) ENV(1) ENV(2)
    if (drum_att < 15) { drum_att += drum_dec; if (drum_att > 15) drum_att = 15; }
}

static void sfx_wall(void)  { sfx_noise = 12; sfx_noise_att = 3; PSGPort = 0xE0 | 0x05; }
static void sfx_boost(void) { sfx_noise = 30; sfx_noise_att = 4; PSGPort = 0xE0 | 0x04; }
static void sfx_bump(void)  { sfx_noise = 6;  sfx_noise_att = 5; PSGPort = 0xE0 | 0x06; }

/* once per game-loop pass; catches up on frames a slow pass skipped so the
 * tempo never drags */
static void sound_frame(unsigned char engine)
{
    unsigned char n = (unsigned char)(vbl_count - snd_last_vbl);
    snd_last_vbl = vbl_count;
    if (n == 0) n = 1; else if (n > 4) n = 4;
    ch2_busy = engine;
    if (mus_on) {
        while (n--) music_frame();
        if (!sfx_beep) psg_vol(0, mch[0].att);
        psg_vol(1, mch[1].att);
        if (!engine) psg_vol(2, mch[2].p ? mch[2].att : 15);
        if (!sfx_noise) psg_vol(3, drum_att);
    }
    if (sfx_beep) { sfx_beep--; if (!sfx_beep) psg_vol(0, 15); }
    /* engine whine on ch2 */
    if (engine) {
        unsigned int per = 760 - (p_speed << 1) - (p_speed >> 1);
        if (boost_timer) per -= (frame_no & 2) ? 24 : 0;
        psg_tone(2, per);
        psg_vol(2, 10);
    } else if (!mus_on) psg_vol(2, 15);
    /* noise SFX */
    if (sfx_noise) {
        psg_vol(3, sfx_noise_att);
        if ((frame_no & 1) && sfx_noise_att < 15) sfx_noise_att++;
        if (--sfx_noise == 0) psg_vol(3, 15);
    }
}

static void beep(unsigned char note, unsigned char len)
{
    psg_tone(0, note_period[note]); psg_vol(0, 1); sfx_beep = len;
}

/* ---------------------------------------------------------------- VRAM helpers */
unsigned int late_frames, last_vbl;

static void hud_putc(unsigned char x, unsigned char y, char c)
{
    const char *p = HUD_CHARS;
    unsigned char i = 0;
    unsigned int t = 0;
    while (p[i]) { if (p[i] == c) { t = FONT_HUD + i; break; } i++; }
    SMS_setTileatXY(x, y, t);
}
static void hud_reset(void);
static void hud_print(unsigned char x, unsigned char y, const char *s)
{
    while (*s) hud_putc(x++, y, *s++);
}
static void hud_num2(unsigned char x, unsigned char y, unsigned char v)
{
    hud_putc(x, y, '0' + v / 10); hud_putc(x + 1, y, '0' + v % 10);
}

/* title / results screens use the full UI font loaded after the title art */
unsigned int ui_base;
static void ui_print(unsigned char x, unsigned char y, const char *s, unsigned char yellow)
{
    const char *p = UI_CHARS;
    SMS_setNextTileatXY(x, y);
    while (*s) {
        unsigned char i = 0;
        unsigned int t = ui_base;
        while (p[i]) { if (p[i] == *s) { t = ui_base + i; break; } i++; }
        if (yellow) t += NUI;
        SMS_setTile(t);
        s++;
    }
}

static void load_title_screen(void)
{
    const unsigned char *b = (const unsigned char *)0x8000;
    unsigned int n;
    SMS_displayOff();
    SMS_setBGScrollX(0);
    SMS_useFirstHalfTilesforSprites(0);     /* menu sprites live in tiles 256+ */
    SMS_initSprites(); SMS_finalizeSprites(); SMS_copySpritestoSAT();
    SMS_mapROMBank(TITLE_BANK);
    SMS_loadBGPalette(b);
    n = b[16] | (b[17] << 8);
    SMS_loadTileMap(0, 0, b + 18, 768 * 2);
    SMS_loadTiles(b + 18 + 1536, 0, n * 32);
    ui_base = n;
    SMS_loadTiles(b + 18 + 1536 + n * 32, n, NUI * 2 * 32);
    SMS_setBackdropColor(0);
}

/* ---------------------------------------------------------------- sidecar */
/* map the displayed frame's sidecar record and point at it (read in place:
 * nothing else touches the ROM slot until the sprites are drawn) */
const Sample *side;
static void load_side(void)
{
    unsigned int g = piece_frame0[pc_piece] + pc_k;
    SMS_mapROMBank(SIDE_BANK0 + (g >> 7));
    side = (const Sample *)(0x8000 + ((g & 127) << 7) + 8);
}

int pj_x, pj_y;
/* 8x8 -> 16 unsigned multiply (SDCC's generic one is ~4x slower) */
static unsigned int umul8(unsigned char a, unsigned char b) __naked __sdcccall(1)
{
    (void)a; (void)b;
    __asm
    ld   e, l
    ld   d, #0
    ld   hl, #0
    ld   b, #8
50001$:
    add  hl, hl
    rla
    jr   nc, 50002$
    add  hl, de
50002$:
    djnz 50001$
    ex   de, hl
    ret
    __endasm;
}

/* signed 8x8 -> 16 multiply, result >> 5:  (lat8 * l) / 32  in pixels.
 * lat8 = lateral offset in 1/8 m, l = screen px per metre x4 */
static int smul8_sr5(signed char a, signed char b) __naked __sdcccall(1)
{
    (void)a; (void)b;
    __asm
    ; a in A, b in L
    ld   c, a
    xor  l              ; sign of the result in bit 7
    ld   b, a
    ld   a, c
    or   a
    jp   p, 51001$
    neg
51001$:
    ld   c, a           ; |a|
    ld   a, l
    or   a
    jp   p, 51002$
    neg
51002$:
    ld   e, a
    ld   d, #0          ; DE = |b|
    ld   hl, #0
    ld   a, c
    push bc
    ld   b, #8
51003$:
    add  hl, hl
    rla
    jr   nc, 51004$
    add  hl, de
51004$:
    djnz 51003$
    pop  bc
    ; >> 5
    ld   a, l
    srl  h
    rra
    srl  h
    rra
    srl  h
    rra
    srl  h
    rra
    srl  h
    rra
    ld   e, a
    ld   d, h
    bit  7, b
    ret  z
    xor  a
    sub  e
    ld   e, a
    sbc  a, a
    sub  d
    ld   d, a
    ret
    __endasm;
}

/* nearest sidecar sample for distance d; the lateral offset follows the
 * road's own right-vector on screen (it rotates in loops and corkscrews) */
signed char pj_lat8;
static unsigned char project(unsigned char d, int lat)
{
    const Sample *sp;
    unsigned char k;
    pj_lat8 = (signed char)(lat >> 5);            /* 1/8 m, |lat| < 7 m */
    if (d >= 48) return 0;
    k = d_k[d];
    if (k == 255) return 0;
    sp = &side[k];
    if (sp->x < -200 || sp->x > 456) return 0;
    pj_x = sp->x + smul8_sr5(pj_lat8, sp->lx);
    pj_y = sp->y + smul8_sr5(pj_lat8, sp->ly);
    return 1;
}

/* ---------------------------------------------------------------- sprites */
/* Own sprite table: 3 byte stores per sprite, copied to the SAT in VBlank
 * with unpaced OUTIs (cheaper than SMSlib's general-purpose path). */
unsigned char spr_y[64], spr_xt[128];
unsigned char spr_n;
static void spr_begin(void) { spr_n = 0; }
unsigned char pm_x, pm_y, pm_tile, pm_w, pm_h;
static void put_fast(void) __naked
{
    __asm
    ld   a, (_spr_n)
    ld   c, a
    ld   b, #0
    ld   hl, #_spr_y
    add  hl, bc
    ex   de, hl
    ld   hl, #_spr_xt
    add  hl, bc
    add  hl, bc
    ld   a, (_pm_h)
    ld   b, a
60001$:
    push bc
    ld   a, (_pm_w)
    ld   b, a
    ld   a, (_pm_x)
    ld   c, a
60002$:
    ld   a, (_spr_n)
    cp   #64
    jr   nc, 60009$
    inc  a
    ld   (_spr_n), a
    ld   a, (_pm_y)
    ld   (de), a
    inc  de
    ld   (hl), c
    inc  hl
    ld   a, (_pm_tile)
    ld   (hl), a
    inc  hl
    inc  a
    ld   (_pm_tile), a
    ld   a, c
    add  a, #8
    ld   c, a
    djnz 60002$
    ld   a, (_pm_y)
    add  a, #8
    ld   (_pm_y), a
    pop  bc
    cp   #185
    ret  nc
    djnz 60001$
    ret
60009$:
    pop  bc
    ret
    __endasm;
}

static void put_meta(int x, int y, unsigned char tile, unsigned char w, unsigned char h)
{
    unsigned char c, by, xx, n;
    unsigned char *py, *pxt;
    if (y < 0 || y > 184) return;
    by = (unsigned char)y;
    if (x >= 0 && x <= 256 - (w << 3)) {
        pm_x = (unsigned char)x; pm_y = by - 1; pm_tile = tile; pm_w = w; pm_h = h;
        put_fast();
        return;
    }
    n = spr_n;
    py = &spr_y[n]; pxt = &spr_xt[n << 1];
    for (; h; h--) {
        if (x >= 0 && x <= 256 - (w << 3)) {
            xx = (unsigned char)x;
            for (c = w; c; c--) {
                if (n >= 64) goto done;
                *py++ = by - 1; *pxt++ = xx; *pxt++ = tile;
                xx += 8; tile++; n++;
            }
        } else {
            int xi = x;
            for (c = w; c; c--) {
                if (n >= 64) goto done;
                if (xi >= 0 && xi <= 248) { *py++ = by - 1; *pxt++ = (unsigned char)xi; *pxt++ = tile; n++; }
                xi += 8; tile++;
            }
        }
        by += 8;
        if (by > 184) break;
    }
done:
    spr_n = n;
}

/* VBlank only: Y table + terminator at 0x3F00, X/tile pairs at 0x3F80 */
static void spr_to_sat(void) __naked
{
    __asm
    ld   a, (_spr_n)
    ld   b, a
    ld   a, #0x00
    di
    out  (0xBF), a
    ld   a, #0x7F
    out  (0xBF), a
    ei
    ld   c, #0xBE
    ld   hl, #_spr_y
    ld   a, b
    or   a
    jr   z, 50010$
50011$:
    outi
    jr   nz, 50011$
50010$:
    ld   a, (_spr_n)
    cp   #64
    jr   z, 50012$
    ld   a, #0xD0
    out  (0xBE), a
50012$:
    ld   a, (_spr_n)
    or   a
    ret  z
    add  a, a
    ld   b, a
    ld   a, #0x80
    di
    out  (0xBF), a
    ld   a, #0x7F
    out  (0xBF), a
    ei
    ld   hl, #_spr_xt
50013$:
    outi
    jr   nz, 50013$
    ret
    __endasm;
}

static const unsigned char opp_tile[NOPP][3] = {
    {SPR_OPP0_0, SPR_OPP0_1, SPR_OPP0_2},
    {SPR_OPP1_0, SPR_OPP1_1, SPR_OPP1_2},
    {SPR_OPP2_0, SPR_OPP2_1, SPR_OPP2_2} };


unsigned char ds_d[NOPP + 1], ds_w[NOPP + 1];
unsigned char pl_idx, pl_cnt;
/* per draw-kind: anchor x/y, width, height (tiles) */
static const unsigned char kind_ax[4] = { PLAYER_AX, OPP_AX0, OPP_AX1, OPP_AX2 };
static const unsigned char kind_ay[4] = { PLAYER_AY, OPP_AY0, OPP_AY1, OPP_AY2 };
static const unsigned char kind_w[4]  = { 4, 3, 2, 1 };
static const unsigned char kind_h[4]  = { 2, 2, 1, 1 };
static void draw_ships(void)
{
    unsigned char n, i, j, d, w, td, tw, kind, tile;
    unsigned int dd;
    int lat;
    spr_begin();
    ds_d[0] = SHIP_D; ds_w[0] = 255; n = 1;
    for (i = 0; i < NOPP; i++) {
        dd = opp[i].pos >= cam_pos ? opp[i].pos - cam_pos : opp[i].pos + lap_len - cam_pos;
        if (dd >= 7 && dd <= VIEW_D) { ds_d[n] = (unsigned char)dd; ds_w[n] = i; n++; }
    }
    for (i = 1; i < n; i++) {           /* nearest first = top priority */
        td = ds_d[i]; tw = ds_w[i];
        for (j = i; j && td < ds_d[j - 1]; j--) { ds_d[j] = ds_d[j - 1]; ds_w[j] = ds_w[j - 1]; }
        ds_d[j] = td; ds_w[j] = tw;
    }
    for (i = 0; i < n; i++) {
        w = ds_w[i]; d = ds_d[i];
        if (w == 255) { kind = 0; lat = p_lat; tile = SPR_PLAYER0 + (steer_frame << 3); }
        else {
            lat = opp[w].lat;
            kind = d < 18 ? 1 : d < 30 ? 2 : 3;
            tile = opp_tile[w][kind - 1];
        }
        if (!project(d, lat)) continue;
        if (pj_y < 0 || pj_y > 166) continue;         /* outside the view window */
        pj_y += WIN_Y - kind_ay[kind];
        if (!kind) {
            if (shake) pj_y += (shake & 1) ? 1 : -1;
            pl_idx = spr_n;
        }
        put_meta(pj_x - kind_ax[kind], pj_y, tile, kind_w[kind], kind_h[kind]);
        if (!kind) pl_cnt = spr_n - pl_idx;
    }
}

/* in-between frames: only the player's 8 sprites move (opponents redraw
 * next frame, alternating with their 30 Hz AI tick) */
static void draw_player_only(void)
{
    unsigned char r, c, x, y, t, *py, *pxt;
    int xi;
    if (pl_cnt != 8 || !project(SHIP_D, p_lat) || pj_y < 0 || pj_y > 166) { draw_ships(); return; }
    xi = pj_x - PLAYER_AX;
    if (xi < 0 || xi > 224) { draw_ships(); return; }
    y = (unsigned char)(WIN_Y + pj_y - PLAYER_AY) - 1;
    if (shake) y += (shake & 1) ? 1 : -1;
    t = SPR_PLAYER0 + (steer_frame << 3);
    py = &spr_y[pl_idx]; pxt = &spr_xt[pl_idx << 1];
    for (r = 2; r; r--) {
        x = (unsigned char)xi;
        for (c = 4; c; c--) { *py++ = y; *pxt++ = x; *pxt++ = t; x += 8; t++; }
        y += 8;
    }
}

/* ---------------------------------------------------------------- race setup */
static void build_race_tilemap(void)
{
    unsigned char y, x;
    for (y = 0; y < 24; y++) {               /* HUD + bar rows blank; the view */
        SMS_setNextTileatXY(0, y);           /* rows are written by ts_load_J  */
        for (x = 0; x < 32; x++) SMS_setTile(0);
    }
}

/* expand the selected track's piece list into per-metre RAM tables */
static void build_track(void)
{
    unsigned char i, n, pid, np = 0;
    unsigned int pos = 0, k, L;
    const signed char *c;
    n = track_npieces[cur_track];
    lap_len = track_len[cur_track];
    memset(trk_padzone, 0, sizeof trk_padzone);
    for (i = 0; i < n; i++) {
        pid = track_pieces[cur_track][i];
        L = piece_len[pid];
        c = &piece_curv[piece_curv_ofs[pid]];
        for (k = 0; k < L; k++) trk_curv[pos + k] = c[k];
        if (piece_pad_s[pid] != 255 && np < MAXPADS) {
            unsigned int pp = pos + piece_pad_s[pid];
            trk_pad_pos[np] = pp;
            trk_pad_lat[np] = piece_pad_lat[pid];
            np++;
            trk_padzone[pp >> 3] = np;
            trk_padzone[(pp + PAD_LEN - 1) >> 3] = np;
        }
        pos += L;
    }
}

static void place_grid(void)
{
    static const signed char lanes[NOPP] = { -1, 1, 0 };
    static const unsigned char bases[NOPP] = { 246, 240, 233 };
    unsigned char i;
    for (i = 0; i < NOPP; i++) {
        opp[i].pos = SHIP_D + 7 + 7 * i;       /* rivals line up ahead of you */
        opp[i].frac = 0; opp[i].lap = 0;
        opp[i].speed = 0;
        opp[i].lat = (i & 1) ? 768 : -768;
        opp[i].base = bases[i];
        opp[i].lane_off = lanes[i] * 300;
        opp[i].boost = 0;
    }
    p_pos = SHIP_D; p_frac = 0; p_speed = 0;   /* camera at the start of piece 0 */
    p_lat = 768; p_latv = 0; p_lap = 0;
    boost_timer = 0; shake = 0; wall_hits = 0; boosts_taken = 0;
    t_sub = t_tenth = t_sec = t_min = 0;
    lap_tenths = 0; best_lap = 0xffff; race_tenths = 0;
    steer_frame = 1; p_place = 4;
    late_frames = 0;
}

static void enter_race(void)
{
    SMS_displayOff();
    SMS_useFirstHalfTilesforSprites(1);
    SMS_loadBGPalette(track_pal[cur_track]);
    SMS_loadSpritePalette(spr_pal);
    SMS_loadTiles(race_tiles, 0, RACE_TILES * 32);
    build_race_tilemap();
    build_track();
    place_grid();
    ts_load_J();
    pc_idx = 0; pc_k = 0; cam_pos = 0; pieces_played = 0;
    pc_piece = track_pieces[cur_track][0];
    ts_begin(pc_piece);
    load_side();
    hud_reset();
    hud_print(1, 0, "LAP");
    hud_print(11, 0, "POS");
    draw_ships();
    spr_to_sat();
    SMS_setBackdropColor(0);
    SMS_displayOn();
    game_state = ST_COUNTDOWN;
    last_vbl = vbl_count;
    countdown = 4;
    state_timer = 0;
    sound_stop();
}

/* one metre of camera travel: play the next step, roll on to the next piece */
static void advance_camera(void)
{
    ts_apply();
    if (++cam_pos >= lap_len) cam_pos = 0;
    if (++pc_k >= piece_len[pc_piece]) {
        pc_k = 0;
        if (++pc_idx >= track_npieces[cur_track]) pc_idx = 0;
        pc_piece = track_pieces[cur_track][pc_idx];
        ts_begin(pc_piece);
        pieces_played++;
    }
}

/* ---------------------------------------------------------------- simulation */
/* lap position measured from the start/finish gate */
static unsigned int rel_pos(unsigned int pos)
{
    return pos >= LINE_POS ? pos - LINE_POS : pos + lap_len - LINE_POS;
}
static unsigned int progress(unsigned char lap, unsigned int pos)
{
    return ((unsigned int)(unsigned char)(lap << 4) << 8) + rel_pos(pos);
}

static void check_pads(unsigned int pos, int lat, unsigned char *boost, unsigned int *speed, unsigned char is_player)
{
    unsigned char k = trk_padzone[pos >> 3];
    if (!k) return;
    k--;
    {
        if ((unsigned int)(pos - trk_pad_pos[k]) < PAD_LEN) {
            int dl = lat - (trk_pad_lat[k] << 4);
            if (dl > -400 && dl < 400 && *boost < 60) {
                *boost = 90;
                *speed = BOOSTSPD;
                if (is_player) { boosts_taken++; sfx_boost(); }
            }
        }
    }
}

static void tick_clock(void)
{
    if (++t_sub >= 6) {
        t_sub = 0; race_tenths++; lap_tenths++;
        if (++t_tenth >= 10) { t_tenth = 0; if (++t_sec >= 60) { t_sec = 0; t_min++; } }
    }
}

static void player_physics(unsigned char autopilot)
{
    unsigned int old = rel_pos(p_pos), adv;
    unsigned char maxs = boost_timer ? BOOSTSPD : MAXSPD;
    unsigned char thrust = autopilot || (keys & PORT_A_KEY_1);
    unsigned char brake = !autopilot && (keys & PORT_A_KEY_2);
    signed char q;
    int cf;
    unsigned int v;

    if (thrust) {
        if (p_speed < maxs) {
            p_speed += 1 + ((maxs - p_speed) >> 5);
            if (p_speed > maxs) p_speed = maxs;
        }
    } else if (p_speed) {
        p_speed -= (p_speed >> 7) + 1;
    }
    if (p_speed > maxs) p_speed -= 2;
    if (brake && p_speed > 60) p_speed -= 3;
    if (autopilot && p_speed > 150) p_speed -= 3;

    steer_frame = 1;
    if (!autopilot) {
        unsigned char st = brake ? 8 : 5;
        if (keys & PORT_A_KEY_LEFT)  { p_latv -= st; steer_frame = 0; }
        if (keys & PORT_A_KEY_RIGHT) { p_latv += st; steer_frame = 2; }
    } else {
        if (p_lat > 64) p_latv -= 3; else if (p_lat < -64) p_latv += 3;
    }
    /* centrifugal push toward the outside of the curve (+curv = left turn) */
    q = trk_curv[p_pos];
    v = p_speed >> 1;
    {
        unsigned char v2 = (unsigned char)(umul8((unsigned char)v, (unsigned char)v) >> 8);
        if (q >= 0) cf = umul8((unsigned char)q, v2) >> 9;
        else        cf = -(int)(umul8((unsigned char)(-q), v2) >> 9);
    }
    p_latv += cf;
    p_latv -= p_latv >> 3;
    p_lat += p_latv >> 1;
    p_lat += p_latv >> 2;

    if (p_lat > WALL)       { p_lat = WALL;  p_latv = -(p_latv >> 1) - 24; p_speed -= p_speed >> 2; shake = 10; wall_hits++; sfx_wall(); }
    else if (p_lat < -WALL) { p_lat = -WALL; p_latv = -(p_latv >> 1) + 24; p_speed -= p_speed >> 2; shake = 10; wall_hits++; sfx_wall(); }
    if (shake) shake--;

    check_pads(p_pos, p_lat, &boost_timer, &p_speed, 1);
    if (boost_timer) boost_timer--;

    adv = p_frac + p_speed;
    p_frac = (unsigned char)adv;
    p_pos += adv >> 8;
    if (p_pos >= lap_len) p_pos -= lap_len;
    if (rel_pos(p_pos) < old) {           /* crossed the start/finish gate */
        if (p_lap >= 1 && lap_tenths < best_lap) best_lap = lap_tenths;
        p_lap++;
        lap_tenths = 0;
        if (p_lap > LAPS) { game_state = ST_FINISHED; state_timer = 0; }
        else if (p_lap > 1) beep(84, 8);
    }
}

Opp co;                     /* opponent being simulated (globals are cheap on Z80) */
static void opp_physics(void)
{
    unsigned char i, aq;
    signed char q;
    int tmax, diff, tl, dl, dd;
    unsigned int pp = progress(p_lap, p_pos), op, old, adv;
    for (i = 0; i < NOPP; i++) {
        memcpy(&co, &opp[i], sizeof(Opp));
        old = co.pos + 24; if (old >= lap_len) old -= lap_len;
        q = trk_curv[old];
        aq = q < 0 ? -q : q;
        tmax = co.base - (((aq << 2) + aq) >> 3);
        diff = (int)(progress(co.lap, co.pos) - pp);
        if (diff > 250) tmax -= 22;
        else if (diff < -120) tmax += 14;
        if (co.boost) { tmax = BOOSTSPD; co.boost--; if (co.boost) co.boost--; }
        if (tmax > BOOSTSPD) tmax = BOOSTSPD;
        if ((int)co.speed < tmax) co.speed += 6;
        else if (co.speed > 6) co.speed -= 6;
        /* racing line: hug the inside of the next bend */
        tl = co.lane_off - (((int)q << 3) + ((int)q << 2));
        if (tl > 1400) tl = 1400; else if (tl < -1400) tl = -1400;
        if (co.lat < tl - 20) co.lat += 20; else if (co.lat > tl + 20) co.lat -= 20;
        if (trk_padzone[co.pos >> 3]) check_pads(co.pos, co.lat, &co.boost, &co.speed, 0);
        old = rel_pos(co.pos);
        adv = co.frac + (co.speed << 1);      /* AI ticks at 30 Hz: double step */
        co.frac = (unsigned char)adv;
        co.pos += adv >> 8;
        if (co.pos >= lap_len) co.pos -= lap_len;
        if (rel_pos(co.pos) < old) co.lap++;
        /* contact with the player */
        op = progress(co.lap, co.pos);
        dd = (int)(op - pp);
        if (dd > -3 && dd < 3) {
            dl = co.lat - p_lat;
            if (dl > -420 && dl < 420) {
                if (dl > 0) { co.lat += 40; p_latv -= 30; } else { co.lat -= 40; p_latv += 30; }
                if (dd > 0) p_speed -= p_speed >> 4; else co.speed -= co.speed >> 4;
                sfx_bump();
            }
        }
        memcpy(&opp[i], &co, sizeof(Opp));
    }
}

static void compute_place(void)
{
    unsigned char i, place = 1;
    unsigned int pp = progress(p_lap, p_pos);
    for (i = 0; i < NOPP; i++)
        if (progress(opp[i].lap, opp[i].pos) > pp) place++;
    p_place = place;
}

/* ---------------------------------------------------------------- HUD */
unsigned char hud_lap, hud_place, hud_tenth, hud_bar, hud_msg;
static void hud_reset(void) { hud_lap = hud_place = hud_tenth = hud_bar = hud_msg = 0xff; }
static void draw_hud(void)
{
    unsigned char i, n, msg;
    unsigned char lap = p_lap < 1 ? 1 : (p_lap > LAPS ? LAPS : p_lap);
    if (lap != hud_lap) {
        hud_lap = lap;
        hud_putc(5, 0, '0' + lap); hud_putc(6, 0, '/'); hud_putc(7, 0, '0' + LAPS);
    }
    if (p_place != hud_place) {
        hud_place = p_place;
        hud_putc(15, 0, '0' + p_place); hud_putc(16, 0, '/'); hud_putc(17, 0, '0' + NOPP + 1);
    }
    if (t_tenth != hud_tenth) {
        hud_tenth = t_tenth;
        hud_putc(29, 0, '0' + t_tenth);
        if (t_tenth == 0 || hud_tenth == 0xff || race_tenths < 2) {
            hud_putc(24, 0, '0' + (t_min % 10)); hud_putc(25, 0, ':');
            hud_num2(26, 0, t_sec); hud_putc(28, 0, '.');
        }
    }
    /* speed bar, row 22 */
    n = (unsigned char)(p_speed >> 4) | (boost_timer ? 0x80 : 0);
    if (n != hud_bar) {
        hud_bar = n;
        SMS_setNextTileatXY(8, 22);
        for (i = 0; i < 16; i++)
            SMS_setTile(i < (n & 0x7f) ? ((n & 0x80) ? BAR0 + 2 : BAR0 + 1) : BAR0);
    }
    /* countdown / status, row 1 */
    if (game_state == ST_COUNTDOWN) msg = countdown;
    else if (game_state == ST_RACE && race_tenths < 15) msg = 10;
    else msg = 0;
    if (msg != hud_msg) {
        hud_msg = msg;
        hud_print(14, 1, msg == 10 ? "GO!" : "   ");
        if (msg >= 1 && msg <= 3) hud_putc(15, 1, '0' + msg);
    }
}

/* ---------------------------------------------------------------- screens */
static void title_screen(void)
{
    load_title_screen();
    ui_print(6, 9, "ANTI-GRAVITY RACING", 0);
    ui_print(2, 23, "4 CIRCUITS-LOOPS-CORKSCREWS", 0);
    SMS_displayOn();
    music_start(SONG_MENU);
    state_timer = 0;
    for (;;) {
        keys_prev = keys;
        keys = SMS_getKeysStatus();
        sound_frame(0);
        SMS_waitForVBlank();
        frame_no++; state_timer++;
        if ((state_timer & 31) == 0) ui_print(8, 20, "PRESS 1 TO RACE", 1);
        else if ((state_timer & 31) == 24) ui_print(8, 20, "               ", 0);
        if (state_timer > 20 && (keys & PORT_A_KEY_1) && !(keys_prev & PORT_A_KEY_1)) break;
    }
    sound_stop();
}

/* ---------------------------------------------------------------- track select */
static void load_thumb(void)
{
    /* 64x40 preview cut from the track's real pre-rendered footage; drawn as
     * sprites with the sprite palette set to the track's own palette */
    const unsigned char *t;
    SMS_mapROMBank(THUMB_BANK);
    t = (const unsigned char *)(0x8000 + cur_track * THUMB_STRIDE);
    SMS_loadSpritePalette(t);
    SMS_loadTiles(t + 16, 448 - THUMB_TILES, THUMB_TILES * 32);
}

static void draw_thumb(void)
{
    unsigned char r, c, t = (unsigned char)(448 - 256 - THUMB_TILES);
    SMS_initSprites();
    for (r = 0; r < 5; r++)
        for (c = 0; c < 8; c++)
            SMS_addSprite(96 + (c << 3), 108 + (r << 3), t++);
    SMS_finalizeSprites();
}

static void select_text(void)
{
    char buf[24];
    unsigned char n, i;
    ui_print(4, 19, "                        ", 0);
    n = strlen(track_name[cur_track]);
    i = 16 - ((n + 4) >> 1);
    buf[0] = '-'; buf[1] = ' ';
    strcpy(buf + 2, track_name[cur_track]);
    buf[n + 2] = ' '; buf[n + 3] = '-'; buf[n + 4] = 0;
    ui_print(i, 19, buf, 1);
    ui_print(4, 20, "                        ", 0);
    n = strlen(track_sub[cur_track]);
    ui_print(16 - (n >> 1), 20, track_sub[cur_track], 0);
    ui_print(4, 21, "                        ", 0);
    n = strlen(song_name[SONG_TRACK0 + cur_track]) + 7;
    i = 16 - (n >> 1);
    ui_print(i, 21, "MUSIC", 0);
    ui_print(i + 7, 21, song_name[SONG_TRACK0 + cur_track], 1);
}

/* returns 1 to race, 0 to go back to the title */
static unsigned char track_select(void)
{
    unsigned char y, go = 0, redraw = 1;
    load_title_screen();
    for (y = 11; y < 23; y++) ui_print(4, y, "                        ", 0);
    ui_print(9, 12, "SELECT CIRCUIT", 1);
    ui_print(5, 22, "1 RACE  2 BACK  ARROWS", 0);
    SMS_displayOn();
    game_state = ST_SELECT;
    state_timer = 0;
    sound_stop();
    for (;;) {
        keys_prev = keys;
        keys = SMS_getKeysStatus();
        sound_frame(0);
        if (redraw) draw_thumb();
        SMS_waitForVBlank();
        frame_no++; state_timer++;
        if (redraw) {
            SMS_displayOff();          /* palette + tiles + text in one go */
            load_thumb();
            SMS_copySpritestoSAT();
            select_text();
            SMS_displayOn();
            music_start(SONG_TRACK0 + cur_track);   /* preview the circuit's tune */
            redraw = 0;
        }
        if (state_timer < 15) continue;
        if ((keys & PORT_A_KEY_RIGHT) && !(keys_prev & PORT_A_KEY_RIGHT)) {
            cur_track = (cur_track + 1) % NTRACKS; redraw = 1; beep(76, 4);
        } else if ((keys & PORT_A_KEY_LEFT) && !(keys_prev & PORT_A_KEY_LEFT)) {
            cur_track = cur_track ? cur_track - 1 : NTRACKS - 1; redraw = 1; beep(76, 4);
        } else if ((keys & PORT_A_KEY_1) && !(keys_prev & PORT_A_KEY_1)) { go = 1; break; }
        else if ((keys & PORT_A_KEY_2) && !(keys_prev & PORT_A_KEY_2)) break;
    }
    sound_stop();
    return go;
}

static void fmt_time(char *b, unsigned int tenths)
{
    unsigned int s = tenths / 10;
    b[0] = '0' + (s / 60) % 10; b[1] = ':';
    b[2] = '0' + (s % 60) / 10; b[3] = '0' + (s % 60) % 10;
    b[4] = '.'; b[5] = '0' + tenths % 10; b[6] = 0;
}

static void results_screen(void)
{
    static const char *const places[4] = { "1ST", "2ND", "3RD", "4TH" };
    char buf[8];
    unsigned char y;
    load_title_screen();
    for (y = 11; y < 23; y++) ui_print(4, y, "                        ", 0);
    ui_print(16 - (strlen(track_name[cur_track]) >> 1), 12, track_name[cur_track], 0);
    ui_print(8, 13, p_place == 1 ? "YOU WIN THE CUP!" : "RACE COMPLETE", 1);
    ui_print(7, 15, "POSITION", 0); ui_print(19, 15, places[p_place - 1], 1);
    ui_print(7, 17, "RACE TIME", 0); fmt_time(buf, race_tenths); ui_print(19, 17, buf, 1);
    ui_print(7, 19, "BEST LAP", 0); fmt_time(buf, best_lap); ui_print(19, 19, buf, 1);
    ui_print(7, 21, "WALL HITS", 0); buf[0] = '0' + wall_hits / 10 % 10; buf[1] = '0' + wall_hits % 10; buf[2] = 0; ui_print(19, 21, buf, 1);
    SMS_displayOn();
    music_start(SONG_MENU);
    state_timer = 0;
    game_state = ST_RESULTS;
    for (;;) {
        keys_prev = keys;
        keys = SMS_getKeysStatus();
        sound_frame(0);
        SMS_waitForVBlank();
        frame_no++; state_timer++;
        if ((state_timer & 31) == 0) ui_print(12, 22, "PRESS 1", 1);
        else if ((state_timer & 31) == 24) ui_print(12, 22, "       ", 0);
        if (state_timer > 60 && (keys & PORT_A_KEY_1) && !(keys_prev & PORT_A_KEY_1)) break;
    }
    sound_stop();
}

static void race(void)
{
    unsigned int target;
    enter_race();
    for (;;) {
        keys_prev = keys;
        keys = SMS_getKeysStatus();
        state_timer++;

        if (game_state == ST_COUNTDOWN) {
            if (state_timer % 60 == 1) {
                countdown--;
                if (countdown) beep(72, 10); else { beep(84, 24); game_state = ST_RACE; music_start(SONG_TRACK0 + cur_track); }
            }
            /* rev the engine on the grid */
            if (keys & PORT_A_KEY_1) { if (p_speed < 120) p_speed += 3; } else if (p_speed > 2) p_speed -= 3; else p_speed = 0;
            if (game_state == ST_RACE) p_speed = p_speed > 100 ? 60 : 0;   /* launch */
        } else if (game_state == ST_RACE) {
            tick_clock();
            player_physics(0);
            if (frame_no & 1) { opp_physics(); if (!(frame_no & 2)) compute_place(); }
            race_draw = 1;
        } else if (game_state == ST_FINISHED) {
            player_physics(1);
            if (frame_no & 1) opp_physics();
            race_draw = 1;
            if (state_timer > 150) break;
        }

        load_side();
        if (race_draw && (frame_no & 1)) draw_player_only(); else draw_ships();
        race_draw = 0;
        sound_frame(game_state != ST_COUNTDOWN || p_speed);

        SMS_waitForVBlank();
        frame_no++;
        spr_to_sat();
        /* the camera trails the ship by SHIP_D metres; step at most 1 m/frame */
        target = p_pos >= SHIP_D ? p_pos - SHIP_D : p_pos + lap_len - SHIP_D;
        if (target != cam_pos) advance_camera();
        draw_hud();
        /* a loop that spanned more than one frame = an overrun */
        if ((unsigned int)(vbl_count - last_vbl) > 1) late_frames++;
        last_vbl = vbl_count;
    }
}

void main(void)
{
    SMS_useFirstHalfTilesforSprites(1);
    SMS_setSpriteMode(SPRITEMODE_NORMAL);
    SMS_setFrameInterruptHandler(&frame_isr);
    sound_stop();
    for (;;) {
        game_state = ST_TITLE;
        title_screen();
        if (!track_select()) continue;
        race();
        results_screen();
    }
}

SMS_EMBED_SEGA_ROM_HEADER(9999, 0);
SMS_EMBED_SDSC_HEADER_AUTO_DATE(1, 0, "Claude", "FLUXLINE",
                                "Anti-gravity racer: pre-rendered 3D track and ships");
