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
#define GRAV      5                   /* gravity: GRAV*grade/256 speed units per frame */
#define STALLSPD  100                 /* below this upside down, the craft loses the track */
#define BOOSTSPD  255
#define WIN_Y     (WIN_TILE_Y * 8)    /* screen y of the video window */
#define PAD_LEN   8
#define MAXPADS   12

enum { ST_TITLE, ST_COUNTDOWN, ST_RACE, ST_FINISHED, ST_RESULTS, ST_SELECT, ST_STANDINGS };

/* ---- state (file-scope globals so the test harness can read them) ---- */
unsigned char game_state;
unsigned int  frame_no;
unsigned int  keys, keys_prev;

unsigned int  p_pos;          /* metres along the lap */
unsigned char p_frac;
int           g_acc;                    /* gravity remainder */
unsigned char stalled, stalls;          /* lost grip while inverted */
unsigned int  p_speed;
int           p_lat, p_latv;  /* 1/256 m, + = right */
unsigned char p_lap;          /* laps started (0 = on the grid) */
unsigned char p_place;
unsigned char boost_timer, shake;
unsigned char wall_hits, boosts_taken;
unsigned char steer_frame;
unsigned char countdown;
unsigned int  state_timer;
unsigned char shield_glow;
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
    unsigned char weapon;     /* held weapon (W_*) */
    unsigned char shield;     /* frames of shield left */
    unsigned char spin;       /* frames of spin-out left */
    unsigned char hold;       /* AI: ticks the weapon has been held */
    int           tl;         /* AI: lateral target (racing line) */
} Opp;
Opp opp[NOPP];

/* ---- weapons ---- */
enum { W_NONE, W_MISSILE, W_MINES, W_SHIELD, W_TURBO };
#define PLAYER     NOPP           /* ship index of the player (rivals are 0..2) */
#define MAXPROJ    6
#define MAXFX      4
#define MISSILE_SPD 340           /* 1/256 m per frame: faster than any craft */
typedef struct { unsigned char type, owner, target, frac; unsigned int pos; int lat; unsigned int ttl; } Proj;
Proj proj[MAXPROJ];
typedef struct { unsigned int pos; int lat; unsigned char t; } Fx;
Fx fx[MAXFX];
unsigned char p_weapon, p_shield, p_spin;
unsigned char hits_dealt, hits_taken, shots_fired, ai_shots;
unsigned int  rng_state = 0xACE1;
static unsigned char rnd(void)
{
    rng_state ^= rng_state << 7; rng_state ^= rng_state >> 9; rng_state ^= rng_state << 8;
    return (unsigned char)rng_state;
}

/* ---- the selected track, expanded into RAM at race start ---- */
unsigned char cur_track;

/* ---------------------------------------------------------------- time trial
 * Solo laps against a ghost of your best lap. A lap is recorded as one sample
 * every 16 frames: how far the craft went (1/8 m) and where it was across the
 * track (1/16 of the usual units). 256 samples cover a 68-second lap in 512
 * bytes. The best lap's recording becomes the ghost, replayed from the line
 * each lap and kept for the circuit until you race another one. */
#define GH_MAX   256
#define GH_STEP  16
unsigned char tt_mode;                    /* time trial (game_mode == MODE_TT) */
enum { MODE_GP, MODE_CHAMP, MODE_TT };
unsigned char game_mode, champ, champ_round;
unsigned char champ_pts[NOPP + 1];        /* rivals 0..2, you = PLAYER */
unsigned char race_order[NOPP + 1];       /* finishing order: craft index per place */
unsigned char race_pts;
static const unsigned char place_pts[4] = { 10, 6, 3, 1 };
static const char *const pilot_name[NOPP + 1] = { "AURUM", "CIRRUS", "JADE", "YOU" };
unsigned int  lap_record[NTRACKS];        /* best lap per circuit, any mode */
unsigned char cup_best;                   /* best championship score */
unsigned char save_ok;
unsigned char rec_d[GH_MAX]; signed char rec_l[GH_MAX];
unsigned int  rec_n, rec_pos0, rl_pos;
unsigned char rec_frac0, rl_frac, rec_t, rec_ok; signed char rec_l0;
unsigned char gh_d[GH_MAX]; signed char gh_l[GH_MAX];
unsigned int  gh_n, gh_pos0, gh_time = 0xffff;
unsigned char gh_frac0, gh_track = 0xff; signed char gh_l0;
unsigned int  gp_i, gp_pos;               /* playback cursor */
unsigned char gp_frac, gp_t, gh_on, new_record;
signed char   gp_lprev;
unsigned int  lap_len;
signed char   trk_curv[MAXLAP];               /* yaw curvature per metre (+ = left) */
signed char   trk_grade[MAXLAP];              /* sin(climb)*126, even; odd = upside down */
unsigned char trk_padzone[(MAXLAP >> 3) + 2];   /* pad index+1 per 8 m */
unsigned int  trk_pad_pos[MAXPADS];
int           trk_pad_lat[MAXPADS];
unsigned char trk_pad_type[MAXPADS];          /* 0 boost, 1 weapon */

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
unsigned int late_frames, last_vbl, late_odd;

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
    SMS_VDPturnOffFeature(VDPFEATURE_LEFTCOLBLANK);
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

/* (lat8 * l) / 32 in pixels, signed: lat8 = lateral offset in 1/8 m, l =
 * screen px per metre x4. Quarter-square multiply: a*b = q[a+b] - q[|a-b|]
 * with q[n] = n*n/4 -- two table reads instead of an 8-step shift-add loop. */
static int smul8_sr5(signed char a, signed char b) __naked __sdcccall(1)
{
    (void)a; (void)b;
    __asm
    ld   c, a
    ld   b, l
    xor  l
    push af              ; sign of the product in bit 7
    ld   a, c
    or   a
    jp   p, 52001$
    neg
52001$:
    ld   c, a            ; |a|
    ld   a, b
    or   a
    jp   p, 52002$
    neg
52002$:
    ld   b, a            ; |b|
    add  a, c            ; |a|+|b|
    ld   l, a
    ld   h, #0
    add  hl, hl
    ld   de, #_qsq
    add  hl, de
    ld   e, (hl)
    inc  hl
    ld   d, (hl)         ; DE = q[|a|+|b|]
    ld   a, c
    sub  b
    jr   nc, 52003$
    neg
52003$:
    ld   l, a
    ld   h, #0
    add  hl, hl
    push de
    ld   de, #_qsq
    add  hl, de
    ld   a, (hl)
    inc  hl
    ld   h, (hl)
    ld   l, a            ; HL = q[||a|-|b||]
    pop  de
    ex   de, hl
    or   a
    sbc  hl, de          ; HL = |a|*|b|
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
    pop  af
    or   a
    ret  p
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
static unsigned int ahead(unsigned int a, unsigned int b);
unsigned char wmsg_t;             /* HUD weapon icon blinks after pickup */
unsigned char tight;             /* the video step left little time this frame */
unsigned int  deferred;
#define TIGHT_LINE 40             /* scanline: later than this after the video step = tight */
unsigned char live_weapons;      /* projectiles + explosions in play */
unsigned char draw_rot;
/* Weapon sprites are computed on the lighter odd frames into a cache;
 * both frame types append the cache after the ships. */
#define WCACHE 16
unsigned char wc_n, wc_y[WCACHE], wc_xt[WCACHE * 2];
unsigned char wpn_idx;
static void wcache_append(void)
{
    unsigned char n = wc_n;
    if (spr_n + n > 64) n = 64 - spr_n;
    memcpy(&spr_y[spr_n], wc_y, n);
    memcpy(&spr_xt[spr_n << 1], wc_xt, n << 1);
    spr_n += n;
}
static void draw_weapons(void)
{
    unsigned char i, d;
    unsigned int dd;
    unsigned char k, shown = 0, base;
    Proj *pr;
    if (!live_weapons) { wc_n = 0; spr_n = wpn_idx; return; }
    spr_n = wpn_idx;
    for (k = 0; k < MAXPROJ && shown < 3; k++) {   /* at most 3 per redraw, rotating */
        if (++draw_rot >= MAXPROJ) draw_rot = 0;
        pr = &proj[draw_rot];
        if (!pr->type) continue;
        dd = ahead(cam_pos, pr->pos);
        if (dd < 7 || dd > VIEW_D) continue;
        d = (unsigned char)dd;
        if (!project(d, pr->lat) || pj_y < 0 || pj_y > 166) continue;
        if (pr->type == W_MISSILE) put_meta(pj_x - 4, WIN_Y + pj_y - 11, SPR_MISSILE, 1, 1);
        else put_meta(pj_x - 4, WIN_Y + pj_y - 6, SPR_MINE + ((frame_no >> 3) & 1), 1, 1);
        shown++;
    }
    for (i = 0; i < MAXFX; i++) {
        if (!fx[i].t) continue;
        dd = ahead(cam_pos, fx[i].pos);
        if (dd < 7 || dd > VIEW_D) continue;
        if (!project((unsigned char)dd, fx[i].lat) || pj_y < 0 || pj_y > 166) continue;
        put_meta(pj_x - 8, WIN_Y + pj_y - 15, SPR_BOOM + (fx[i].t > 12 ? 0 : 4), 2, 2);
    }
    /* keep what was just drawn for the even frames */
    base = wpn_idx;
    wc_n = spr_n - base;
    if (wc_n > WCACHE) wc_n = WCACHE;
    memcpy(wc_y, &spr_y[base], wc_n);
    memcpy(wc_xt, &spr_xt[base << 1], wc_n << 1);
}
unsigned char pl_idx, pl_cnt;
/* per draw-kind: anchor x/y, width, height (tiles) */
static const unsigned char kind_ax[4] = { PLAYER_AX, OPP_AX0, OPP_AX1, OPP_AX2 };
static const unsigned char kind_ay[4] = { PLAYER_AY, OPP_AY0, OPP_AY1, OPP_AY2 };
static const unsigned char kind_w[4]  = { 4, 3, 2, 1 };
static const unsigned char kind_h[4]  = { 3, 3, 2, 1 };   /* ships + cast shadow */
/* ---------------------------------------------------------------- battery save
 * Cartridge RAM, mapped over slot 2 while enabled:
 *   0   "FLX1"
 *   4   lap_record[4] (u16), cup_best, pad
 *   14  checksum of bytes 0..13
 *   64  + t*528: ghost for circuit t: n, pos0 (u16), frac0, l0, time (u16),
 *       d[256], l[256], checksum of the 520 bytes before it
 * A bad magic or checksum (a new cartridge, a flat battery) starts afresh. */
#define SAVE ((unsigned char *)0x8000)
#define GH_REC 528
static unsigned int sum_bytes(const unsigned char *p, unsigned int n)
{
    unsigned int s = 0x5A5A;
    while (n--) s = (s << 1 | s >> 15) + *p++;
    return s;
}
static void save_header(void)
{
    unsigned char *h = SAVE;
    unsigned int c;
    SMS_enableSRAM();
    h[0] = 'F'; h[1] = 'L'; h[2] = 'X'; h[3] = '1';
    memcpy(h + 4, lap_record, sizeof lap_record);
    h[12] = cup_best; h[13] = 0;
    c = sum_bytes(h, 14); h[14] = c; h[15] = c >> 8;
    SMS_disableSRAM();
}
static void save_load(void)
{
    unsigned char *h = SAVE, t;
    unsigned int c;
    SMS_enableSRAM();
    c = sum_bytes(h, 14);
    save_ok = h[0] == 'F' && h[1] == 'L' && h[2] == 'X' && h[3] == '1'
              && h[14] == (unsigned char)c && h[15] == (unsigned char)(c >> 8);
    if (save_ok) { memcpy(lap_record, h + 4, sizeof lap_record); cup_best = h[12]; }
    else {
        for (t = 0; t < NTRACKS; t++) { lap_record[t] = 0xffff; h[64 + t * GH_REC] = 0; h[64 + t * GH_REC + 1] = 0; }
        cup_best = 0;
    }
    SMS_disableSRAM();
    if (!save_ok) save_header();
}
static void ghost_save(void)
{
    unsigned char *g = SAVE + 64 + cur_track * GH_REC;
    unsigned int c;
    SMS_enableSRAM();
    g[0] = gh_n; g[1] = gh_n >> 8; g[2] = gh_pos0; g[3] = gh_pos0 >> 8;
    g[4] = gh_frac0; g[5] = gh_l0; g[6] = gh_time; g[7] = gh_time >> 8;
    memcpy(g + 8, gh_d, GH_MAX); memcpy(g + 8 + GH_MAX, gh_l, GH_MAX);
    c = sum_bytes(g, 520); g[520] = c; g[521] = c >> 8;
    SMS_disableSRAM();
}
static void ghost_load(void)
{
    unsigned char *g = SAVE + 64 + cur_track * GH_REC;
    unsigned int c, n;
    gh_n = 0; gh_time = 0xffff; gh_track = cur_track;
    SMS_enableSRAM();
    c = sum_bytes(g, 520);
    n = g[0] | (g[1] << 8);
    if (n && n <= GH_MAX && g[520] == (unsigned char)c && g[521] == (unsigned char)(c >> 8)) {
        gh_n = n; gh_pos0 = g[2] | (g[3] << 8); gh_frac0 = g[4]; gh_l0 = g[5];
        gh_time = g[6] | (g[7] << 8);
        memcpy(gh_d, g + 8, GH_MAX); memcpy(gh_l, g + 8 + GH_MAX, GH_MAX);
    }
    SMS_disableSRAM();
}

static void ghost_start_lap(void)
{
    rec_n = 0; rec_ok = 1; rec_t = 0;
    rec_pos0 = rl_pos = p_pos; rec_frac0 = rl_frac = p_frac; rec_l0 = (signed char)(p_lat >> 4);
    gh_on = 0;
    if (gh_track == cur_track && gh_n) {
        gp_i = 0; gp_t = 0; gp_pos = gh_pos0; gp_frac = gh_frac0; gp_lprev = gh_l0;
        opp[0].pos = gp_pos; opp[0].lat = (int)gp_lprev << 4;
        gh_on = 1;
    }
}
/* the lap just completed in `tenths`: keep it as the ghost if it's the best */
static void ghost_end_lap(unsigned int tenths)
{
    if (!rec_ok || !rec_n) return;
    if (gh_track != cur_track || tenths < gh_time) {
        memcpy(gh_d, rec_d, rec_n); memcpy(gh_l, rec_l, rec_n);
        gh_n = rec_n; gh_pos0 = rec_pos0; gh_frac0 = rec_frac0; gh_l0 = rec_l0;
        gh_time = tenths; gh_track = cur_track; new_record = 1;
    }
}
static void ghost_frame(void)
{
    unsigned int f, d;
    signed char l;
    /* record */
    if (rec_ok && ++rec_t == GH_STEP) {
        rec_t = 0;
        if (rec_n == GH_MAX) rec_ok = 0;              /* lap too slow to keep */
        else {
            d = p_pos >= rl_pos ? p_pos - rl_pos : p_pos + lap_len - rl_pos;
            f = ((d << 8) + p_frac - rl_frac) >> 5;
            if (f > 255) f = 255;
            rec_d[rec_n] = (unsigned char)f; rec_l[rec_n] = (signed char)(p_lat >> 4); rec_n++;
            f = rl_frac + (f << 5);
            rl_pos += f >> 8; rl_frac = (unsigned char)f;
            if (rl_pos >= lap_len) rl_pos -= lap_len;
        }
    }
    /* play back */
    if (!gh_on) return;
    d = gh_d[gp_i];
    l = gh_l[gp_i];
    f = gp_frac + ((d * gp_t) << 1);
    opp[0].pos = gp_pos + (f >> 8);
    if (opp[0].pos >= lap_len) opp[0].pos -= lap_len;
    opp[0].lat = ((int)gp_lprev << 4) + ((((int)l - gp_lprev) * gp_t));
    if (++gp_t == GH_STEP) {
        gp_t = 0;
        f = gp_frac + (d << 5);
        gp_pos += f >> 8; gp_frac = (unsigned char)f;
        if (gp_pos >= lap_len) gp_pos -= lap_len;
        gp_lprev = l;
        if (++gp_i >= gh_n) gh_on = 0;                 /* the ghost has finished its lap */
    }
}

static void draw_ships(void)
{
    unsigned char n, i, j, d, w, td, tw, kind, tile;
    unsigned int dd;
    int lat;
    spr_begin();
    ds_d[0] = SHIP_D; ds_w[0] = 255; n = 1;
    for (i = 0; i < NOPP; i++) {
        if (tt_mode && (i || !gh_on)) break;          /* time trial: just the ghost */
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
        if (w == 255) { kind = 0; lat = p_lat; tile = SPR_PLAYER0 + steer_frame * 12; }
        else {
            if (opp[w].shield && (frame_no & 2)) continue;     /* shielded: flicker */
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
    wpn_idx = spr_n;
    wcache_append();
}

/* in-between frames: only the player's 12 sprites (craft + shadow) move;
 * opponents redraw next frame, alternating with their 30 Hz AI tick */
static void draw_player_only(void)
{
    unsigned char keep;
    int xi, yi;
    if (pl_cnt != 12 || !project(SHIP_D, p_lat) || pj_y < 0 || pj_y > 166) { draw_ships(); return; }
    xi = pj_x - PLAYER_AX;
    yi = WIN_Y + pj_y - PLAYER_AY;
    if (xi < 0 || xi > 224 || yi > 168) { draw_ships(); return; }
    if (shake) yi += (shake & 1) ? 1 : -1;
    /* rewrite the player's 12 entries in place with the asm writer */
    keep = spr_n; spr_n = pl_idx;
    pm_x = (unsigned char)xi; pm_y = (unsigned char)yi - 1;
    pm_tile = SPR_PLAYER0 + steer_frame * 12; pm_w = 4; pm_h = 3;
    put_fast();
    spr_n = keep;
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
    SMS_mapROMBank(THUMB_BANK);               /* curvature and grade tables */
    memset(trk_padzone, 0, sizeof trk_padzone);
    for (i = 0; i < n; i++) {
        pid = track_pieces[cur_track][i];
        L = piece_len[pid];
        c = (const signed char *)TABLES_ADDR + piece_curv_ofs[pid];
        for (k = 0; k < L; k++) trk_curv[pos + k] = c[k];
        c = (const signed char *)(TABLES_ADDR + CURV_BYTES) + piece_curv_ofs[pid];
        for (k = 0; k < L; k++) trk_grade[pos + k] = c[k];
        if (piece_pad_s[pid] != 255 && np < MAXPADS) {
            unsigned int pp = pos + piece_pad_s[pid];
            trk_pad_pos[np] = pp;
            trk_pad_lat[np] = piece_pad_lat[pid];
            trk_pad_type[np] = piece_pad_type[pid];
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
        opp[i].weapon = opp[i].shield = opp[i].spin = opp[i].hold = 0;
        opp[i].tl = opp[i].lat;
    }
    p_pos = SHIP_D; p_frac = 0; p_speed = 0;   /* camera at the start of piece 0 */
    p_lat = 768; p_latv = 0; p_lap = 0;
    boost_timer = 0; shake = 0; wall_hits = 0; boosts_taken = 0;
    t_sub = t_tenth = t_sec = t_min = 0;
    lap_tenths = 0; best_lap = 0xffff; race_tenths = 0;
    steer_frame = 1; p_place = 4;
    late_frames = 0;
    p_weapon = p_shield = p_spin = 0;
    hits_dealt = hits_taken = shots_fired = ai_shots = 0;
    memset(proj, 0, sizeof proj);
    memset(fx, 0, sizeof fx);
    live_weapons = 0; wc_n = 0; wmsg_t = 0; g_acc = 0; stalled = 0; stalls = 0;
    rng_state ^= vbl_count | 1;
    gh_on = 0; rec_ok = 0; new_record = 0;
    if (tt_mode) {                            /* alone on the grid */
        p_place = 1;
        opp[0].shield = 1;                    /* the ghost flickers */
        if (gh_track != cur_track) ghost_load();   /* from the battery save */
    }
}

static void enter_race(void)
{
    SMS_displayOff();
    SMS_useFirstHalfTilesforSprites(1);
    SMS_loadBGPalette(track_pal[cur_track]);
    SMS_loadSpritePalette(spr_pal);
    SMS_mapROMBank(THUMB_BANK);               /* race tiles live in the table bank */
    SMS_loadTiles((const void *)RACE_TILES_ADDR, 0, RACE_TILES * 32);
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
    /* blank the leftmost 8 px column (VDP reg 0 bit 5): sprites can't sit at
     * negative x, so ships sliding off the left edge used to pop out a whole
     * 8 px column at a time -- under the mask they now slide out cleanly */
    SMS_VDPturnOnFeature(VDPFEATURE_LEFTCOLBLANK);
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

static unsigned char random_weapon(void)
{
    static const unsigned char pool[8] = { W_MISSILE, W_MISSILE, W_MISSILE, W_MINES,
                                           W_MINES, W_SHIELD, W_TURBO, W_TURBO };
    return pool[rnd() & 7];
}

/* boost pads give speed; weapon pads hand out a random weapon if the craft
 * has none. Rivals don't aim for the weapon pads, so they get one half the
 * time they pass one, wherever they are across the track. */
static void check_pads(unsigned int pos, int lat, unsigned char *boost, unsigned int *speed,
                       unsigned char *weapon, unsigned char is_player)
{
    unsigned char k = trk_padzone[pos >> 3];
    int dl;
    if (!k) return;
    k--;
    if ((unsigned int)(pos - trk_pad_pos[k]) >= PAD_LEN) return;
    dl = lat - (trk_pad_lat[k] << 4);
    if (trk_pad_type[k]) {
        if (tt_mode) return;
        if (*weapon) return;
        if (is_player) {
            if (dl > -700 && dl < 700) { *weapon = random_weapon(); beep(91, 6); wmsg_t = 96; }
        } else if ((unsigned int)(pos - trk_pad_pos[k]) < 2 && (rnd() & 1)) *weapon = random_weapon();
        return;
    }
    if (dl > -400 && dl < 400 && *boost < 60) {
        *boost = 90;
        *speed = BOOSTSPD;
        if (is_player) { boosts_taken++; sfx_boost(); }
    }
}

/* metres from a ahead to b along the lap (0 .. lap_len-1) */
static unsigned int ahead(unsigned int a, unsigned int b)
{
    return b >= a ? b - a : b + lap_len - a;
}
static unsigned int ship_pos(unsigned char i) { return i == PLAYER ? p_pos : opp[i].pos; }
static int ship_lat(unsigned char i) { return i == PLAYER ? p_lat : opp[i].lat; }

static void sfx_launch(void) { sfx_noise = 14; sfx_noise_att = 2; PSGPort = 0xE0 | 0x04; }
static void sfx_boom(void)   { sfx_noise = 40; sfx_noise_att = 0; PSGPort = 0xE0 | 0x06; }

static void add_fx(unsigned int pos, int lat)
{
    unsigned char i;
    live_weapons = 1;
    for (i = 0; i < MAXFX; i++) if (!fx[i].t) { fx[i].pos = pos; fx[i].lat = lat; fx[i].t = 24; return; }
}

/* a missile or mine connects: shields absorb it, otherwise a spin-out */
static void ship_hit(unsigned char i, unsigned char attacker)
{
    add_fx(ship_pos(i), ship_lat(i));
    if (i == PLAYER) {
        if (p_shield) { beep(96, 4); return; }
        p_spin = 60; p_speed >>= 2; p_latv += (rnd() & 1) ? 60 : -60; shake = 20;
        hits_taken++;
        sfx_boom();
    } else {
        Opp *o = &opp[i];
        if (o->shield) return;
        o->spin = 10;                 /* rivals think every 6 frames: = 60 frames */
        o->speed >>= 2;
        if (attacker == PLAYER) { hits_dealt++; sfx_boom(); }
    }
}

/* nearest craft ahead of ship `from` within `range` metres, 255 if none */
static unsigned char find_target(unsigned char from, unsigned int range)
{
    unsigned char i, best = 255;
    unsigned int d, bd = range, p0 = ship_pos(from);
    for (i = 0; i <= NOPP; i++) {
        if (i == from) continue;
        d = ahead(p0, ship_pos(i));
        if (d >= 3 && d < bd) { bd = d; best = i; }
    }
    return best;
}

static Proj *new_proj(void)
{
    unsigned char i;
    live_weapons = 1;
    for (i = 0; i < MAXPROJ; i++) if (!proj[i].type) return &proj[i];
    return 0;
}

static void use_weapon(unsigned char who, unsigned char w)
{
    Proj *pr;
    unsigned char k;
    unsigned int pos = ship_pos(who);
    int lat = ship_lat(who);
    switch (w) {
    case W_MISSILE:
        if (!(pr = new_proj())) return;
        pr->type = W_MISSILE; pr->owner = who; pr->target = find_target(who, 160);
        pr->pos = pos + 2; if (pr->pos >= lap_len) pr->pos -= lap_len;
        pr->frac = 0; pr->lat = lat; pr->ttl = 240;
        if (who == PLAYER) { shots_fired++; sfx_launch(); } else ai_shots++;
        break;
    case W_MINES:                         /* a fan of three behind the craft */
        for (k = 0; k < 3; k++) {
            if (!(pr = new_proj())) return;
            pr->type = W_MINES; pr->owner = who; pr->target = 255;
            pr->pos = pos >= 4 + k * 3 ? pos - 4 - k * 3 : pos + lap_len - 4 - k * 3;
            pr->frac = 0; pr->lat = lat + (k == 0 ? 0 : k == 1 ? -420 : 420); pr->ttl = 900;
        }
        if (who == PLAYER) beep(60, 6);
        break;
    case W_SHIELD:
        if (who == PLAYER) { p_shield = 255; beep(79, 10); } else opp[who].shield = 40;
        break;
    case W_TURBO:
        if (who == PLAYER) { boost_timer = 180; p_speed = BOOSTSPD; sfx_boost(); }
        else { opp[who].boost = 180; opp[who].speed = BOOSTSPD; }
        break;
    }
}

/* projectiles tick at 30 Hz alongside the AI (double steps) */
unsigned int sh_pos[NOPP + 1];
int          sh_lat[NOPP + 1];
/* projectiles tick at 30 Hz with the AI (double steps); after a heavy video
 * step the tick is skipped, which just holds them still for two frames */
static void proj_update(void)
{
    unsigned char i, j, any = 0;
    Proj *pr = proj;
    unsigned int adv, d, mp;
    int dl, tl, ml;
    if (!live_weapons) return;
    for (i = 0; i < MAXFX; i++) if (fx[i].t) { fx[i].t = fx[i].t > 2 ? fx[i].t - 2 : 0; any |= fx[i].t; }
    for (i = 0; i < MAXPROJ; i++) any |= proj[i].type;
    live_weapons = any;
    if (!any) return;
    for (j = 0; j < NOPP; j++) { sh_pos[j] = opp[j].pos; sh_lat[j] = opp[j].lat; }
    sh_pos[PLAYER] = p_pos; sh_lat[PLAYER] = p_lat;
    for (i = 0; i < MAXPROJ; i++, pr++) {
        if (!pr->type) continue;
        if (pr->type == W_MISSILE) {
            if (pr->ttl <= 2) { pr->type = 0; continue; }
            pr->ttl -= 2;
            adv = pr->frac + (MISSILE_SPD << 1);
            pr->frac = (unsigned char)adv;
            pr->pos += adv >> 8;
            if (pr->pos >= lap_len) pr->pos -= lap_len;
            if (pr->target == 255) continue;
            tl = sh_lat[pr->target];                   /* home in sideways */
            if (pr->lat < tl - 28) pr->lat += 28; else if (pr->lat > tl + 28) pr->lat -= 28; else pr->lat = tl;
            d = ahead(pr->pos, sh_pos[pr->target]);
            if (d <= 2 || d >= lap_len - 2) {
                dl = pr->lat - tl;
                if (dl > -360 && dl < 360) { ship_hit(pr->target, pr->owner); pr->type = 0; }
            } else if (d > 200) pr->type = 0;          /* target got behind it */
        } else {                                       /* mine: armed after 1 s */
            if (pr->ttl <= 2) { pr->type = 0; continue; }
            pr->ttl -= 2;
            if (pr->ttl > 900 - 60) continue;
            mp = pr->pos; ml = pr->lat;
            for (j = 0; j <= NOPP; j++) {
                if (sh_pos[j] - mp > 2) continue;      /* craft just over the mine? */
                dl = ml - sh_lat[j];
                if (dl > -330 && dl < 330) { ship_hit(j, pr->owner); pr->type = 0; break; }
            }
        }
    }
}

/* rival tactics, a few times a second */
static void opp_weapons(void)
{
    unsigned char i, t;
    Opp *o = opp;
    for (i = 0; i < NOPP; i++, o++) {
        if (!o->weapon || o->spin) continue;
        o->hold++;
        switch (o->weapon) {
        case W_MISSILE:
            t = find_target(i, 90);
            if (t == 255 || o->hold < 2) continue;
            break;
        case W_MINES:                              /* someone close behind? */
            t = 0;
            if (ahead(p_pos, o->pos) < 40 && ahead(p_pos, o->pos) > 6) t = 1;
            if (!t && o->hold < 40) continue;
            break;
        case W_SHIELD:
            if (o->hold < 6) continue;
            break;
        case W_TURBO: {
            signed char q = trk_curv[o->pos];
            if ((q > 12 || q < -12) && o->hold < 20) continue;
            break; }
        }
        use_weapon(i, o->weapon);
        o->weapon = 0; o->hold = 0;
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
    unsigned char thrust = autopilot || ((keys & PORT_A_KEY_1) && !p_spin);
    unsigned char brake = !autopilot && (keys & PORT_A_KEY_DOWN);   /* Down = airbrake */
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
    {   /* gravity along the track: climbs bleed speed, drops give it back */
        signed char g = trk_grade[p_pos];
        signed char d;
        g_acc += (int)(g >> 1) * (GRAV * 2);
        d = (signed char)(g_acc >> 8);
        g_acc -= (int)d << 8;
        if (d > 0) p_speed = p_speed > (unsigned char)d ? p_speed - d : 0;
        else if (d < 0) p_speed -= d;
        if (p_speed > maxs && g >= -4) p_speed -= 2;    /* downhill may overspeed */
        if (p_speed > BOOSTSPD) p_speed = BOOSTSPD;      /* the video advances at most 1 m per frame */
        /* too slow on a steep climb or upside down: the craft loses grip
         * and tumbles (it can't roll back, so the track clamps hold it at
         * a crawl while it recovers) */
        if ((g & 1) || g > 40) {
            if (!stalled && p_speed < STALLSPD && !autopilot) {
                stalled = 1; stalls++;
                p_spin = 50; shake = 24; sfx_wall();
            }
            if (p_speed < 60) p_speed = 60;
        } else stalled = 0;
    }
    if (brake && p_speed > 60) p_speed -= 3;
    if (autopilot && p_speed > 150) p_speed -= 3;

    steer_frame = 1;
    if (p_spin) {                         /* spinning out: no control, craft twirls */
        p_spin--;
        steer_frame = (p_spin & 4) ? 0 : 2;
        if (p_speed > 40) p_speed -= 2;
    } else if (!autopilot) {
        unsigned char st = brake ? 8 : 5;
        if ((keys & PORT_A_KEY_2) && !(keys_prev & PORT_A_KEY_2)) {   /* 2 = fire */
            if (p_weapon) {
                use_weapon(PLAYER, p_weapon);
                p_weapon = 0;
            } else beep(40, 4);                                  /* empty: low blip */
        }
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

    check_pads(p_pos, p_lat, &boost_timer, &p_speed, &p_weapon, 1);
    if (boost_timer) boost_timer--;
    if (p_shield) p_shield--;

    adv = p_frac + p_speed;
    p_frac = (unsigned char)adv;
    p_pos += adv >> 8;
    if (p_pos >= lap_len) p_pos -= lap_len;
    if (rel_pos(p_pos) < old) {           /* crossed the start/finish gate */
        if (p_lap >= 1 && lap_tenths < best_lap) best_lap = lap_tenths;
        if (tt_mode) {
            if (p_lap >= 1) ghost_end_lap(lap_tenths);
            if (p_lap < LAPS) ghost_start_lap(); else { rec_ok = 0; gh_on = 0; }
        }
        p_lap++;
        lap_tenths = 0;
        if (p_lap > LAPS) { game_state = ST_FINISHED; state_timer = 0; }
        else if (p_lap > 1) beep(84, 8);
    }
}

/* Rivals are only redrawn on the even frames, so they move on the odd ones
 * (double steps), and their decisions run round-robin: one rival "thinks"
 * per odd frame, so each thinks every 6 frames. The even frames are left
 * for the full sprite redraw and the projectiles. */
static void opp_move(void)
{
    unsigned char i;
    Opp *o = opp;
    unsigned int adv, old;
    for (i = 0; i < NOPP; i++, o++) {
        old = o->pos;
        adv = o->frac + (o->speed << 1);
        o->frac = (unsigned char)adv;
        o->pos += adv >> 8;
        if (o->pos >= lap_len) o->pos -= lap_len;
        if (old < LINE_POS && o->pos >= LINE_POS) o->lap++;        /* through the gate */
        if (o->lat < o->tl - 14) o->lat += 14; else if (o->lat > o->tl + 14) o->lat -= 14;
    }
}

unsigned char think_idx;
static void opp_think(void)
{
    Opp *o;
    unsigned char aq;
    signed char q;
    int tmax, diff, tl, dl, dd;
    unsigned int pp, ahead_pos;
    if (++think_idx >= NOPP) think_idx = 0;
    o = &opp[think_idx];
    pp = progress(p_lap, p_pos);
    ahead_pos = o->pos + 24; if (ahead_pos >= lap_len) ahead_pos -= lap_len;
    q = trk_curv[ahead_pos];
    aq = q < 0 ? -q : q;
    tmax = o->base - (((aq << 2) + aq) >> 3);
    diff = (int)(progress(o->lap, o->pos) - pp);
    if (diff > 250) tmax -= 22;
    else if (diff < -120) tmax += 14;
    if (o->boost) { tmax = BOOSTSPD; o->boost = o->boost > 6 ? o->boost - 6 : 0; }
    if (o->shield) o->shield--;
    if (o->spin) { o->spin--; tmax = 30; o->lat += (o->spin & 1) ? 90 : -90; }
    tmax -= trk_grade[o->pos] >> 2;      /* gravity */
    if (tmax > BOOSTSPD) tmax = BOOSTSPD;
    if ((int)o->speed < tmax) o->speed += 18;
    else if (o->speed > 18) o->speed -= 18;
    if (o->speed > BOOSTSPD) o->speed = BOOSTSPD;
    /* racing line: hug the inside of the next bend */
    tl = o->lane_off - (((int)q << 3) + ((int)q << 2));
    if (tl > 1400) tl = 1400; else if (tl < -1400) tl = -1400;
    o->tl = tl;
    if (trk_padzone[o->pos >> 3]) check_pads(o->pos, o->lat, &o->boost, &o->speed, &o->weapon, 0);
    /* contact with the player */
    dd = (int)(progress(o->lap, o->pos) - pp);
    if (dd > -3 && dd < 3) {
        dl = o->lat - p_lat;
        if (dl > -420 && dl < 420) {
            if (dl > 0) { o->lat += 60; p_latv -= 30; } else { o->lat -= 60; p_latv += 30; }
            if (dd > 0) p_speed -= p_speed >> 4; else o->speed -= o->speed >> 4;
            sfx_bump();
        }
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
unsigned char hud_lap, hud_place, hud_tenth, hud_bar, hud_msg, hud_weapon;
static void hud_reset(void) { hud_lap = hud_place = hud_tenth = hud_bar = hud_msg = hud_weapon = 0xff; }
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
        hud_putc(15, 0, '0' + p_place); hud_putc(16, 0, '/'); hud_putc(17, 0, tt_mode ? '1' : '0' + NOPP + 1);
    }
    if (t_tenth != hud_tenth) {
        hud_tenth = t_tenth;
        hud_putc(29, 0, '0' + t_tenth);
        if (t_tenth == 0 || hud_tenth == 0xff || race_tenths < 2) {
            hud_putc(24, 0, '0' + (t_min % 10)); hud_putc(25, 0, ':');
            hud_num2(26, 0, t_sec); hud_putc(28, 0, '.');
        }
    }
    /* held weapon, as an icon between POS and the timer */
    if (wmsg_t) wmsg_t--;
    n = (wmsg_t & 8) ? 0 : p_weapon;      /* blink just after a pickup */
    if (n != hud_weapon) {
        hud_weapon = n;
        if (n) {
            SMS_setTileatXY(19, 0, HUD_ICON0 + ((n - 1) << 1));
            SMS_setTileatXY(20, 0, HUD_ICON0 + ((n - 1) << 1) + 1);
        } else { SMS_setTileatXY(19, 0, 0); SMS_setTileatXY(20, 0, 0); }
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

static void mode_text(void);
static void fmt_time(char *b, unsigned int tenths);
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
    mode_text();
}

static void mode_text(void)
{
    static const char *const mname[3] = { "- GRAND PRIX -", "- CHAMPIONSHIP -", "- TIME TRIAL -" };
    char buf[24];
    unsigned char n;
    ui_print(4, 12, "                        ", 0);
    ui_print(game_mode == MODE_CHAMP ? 8 : 9, 12, mname[game_mode], 1);
    /* bottom line: the record for this mode */
    ui_print(4, 21, "                        ", 0);
    if (game_mode == MODE_CHAMP) {
        ui_print(5, 21, "4 RACES  BEST SCORE", 0);
        buf[0] = cup_best >= 10 ? '0' + cup_best / 10 : ' '; buf[1] = cup_best ? '0' + cup_best % 10 : '-'; buf[2] = 0;
        ui_print(25, 21, buf, 1);
    } else if (game_mode == MODE_TT) {
        ui_print(7, 21, "LAP RECORD", 0);
        if (lap_record[cur_track] == 0xffff) ui_print(18, 21, "-:--.-", 1);
        else { fmt_time(buf, lap_record[cur_track]); ui_print(18, 21, buf, 1); }
    } else {
        n = strlen(song_name[SONG_TRACK0 + cur_track]) + 7;
        ui_print(16 - (n >> 1), 21, "MUSIC", 0);
        ui_print(16 - (n >> 1) + 7, 21, song_name[SONG_TRACK0 + cur_track], 1);
    }
}

/* returns 1 to race, 0 to go back to the title */
static unsigned char track_select(void)
{
    unsigned char y, go = 0, redraw = 1;
    load_title_screen();
    for (y = 11; y < 23; y++) ui_print(4, y, "                        ", 0);
    mode_text();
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
        } else if ((keys & (PORT_A_KEY_UP | PORT_A_KEY_DOWN)) & ~keys_prev) {
            if (keys & PORT_A_KEY_DOWN & ~keys_prev) game_mode = game_mode == MODE_TT ? MODE_GP : game_mode + 1;
            else game_mode = game_mode ? game_mode - 1 : MODE_TT;
            tt_mode = game_mode == MODE_TT; champ = game_mode == MODE_CHAMP;
            beep(79, 4);                     /* up/down: grand prix / championship / time trial */
            SMS_waitForVBlank(); mode_text();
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

static const char *const places[4] = { "1ST", "2ND", "3RD", "4TH" };

/* finishing order: your place is fixed when you cross the line; the rivals
 * fill the other places by how far round they've got */
static void finish_order(void)
{
    unsigned char i, j, k, t, pl = 0;
    unsigned int pr[NOPP];
    unsigned char idx[NOPP];
    for (i = 0; i < NOPP; i++) { idx[i] = i; pr[i] = progress(opp[i].lap, opp[i].pos); }
    for (i = 1; i < NOPP; i++)                       /* insertion sort, furthest first */
        for (j = i; j && pr[idx[j]] > pr[idx[j - 1]]; j--) { t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t; }
    for (k = 0, i = 0; k < NOPP + 1; k++)
        race_order[k] = (k == p_place - 1) ? PLAYER : idx[i++];
    (void)pl;
}

static void wait_press(void)
{
    state_timer = 0;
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
}

static void results_screen(void)
{
    char buf[24];
    unsigned char y, i, rec = 0;
    /* records first: they go to the battery save */
    if (best_lap < lap_record[cur_track]) { lap_record[cur_track] = best_lap; rec = 1; save_header(); }
    if (tt_mode && new_record) ghost_save();
    if (!tt_mode) {
        finish_order();
        race_pts = place_pts[p_place - 1];
        if (champ) for (i = 0; i < NOPP + 1; i++) champ_pts[race_order[i]] += place_pts[i];
    }
    load_title_screen();
    for (y = 11; y < 23; y++) ui_print(4, y, "                        ", 0);
    ui_print(16 - (strlen(track_name[cur_track]) >> 1), 12, track_name[cur_track], 0);
    if (tt_mode) {
        ui_print(rec ? 9 : new_record ? 10 : 11, 13, rec ? "NEW LAP RECORD!" : new_record ? "GHOST BEATEN!" : "TIME TRIAL", 1);
        ui_print(7, 15, "RACE TIME", 0); fmt_time(buf, race_tenths); ui_print(19, 15, buf, 1);
        ui_print(7, 17, "BEST LAP", 0); fmt_time(buf, best_lap); ui_print(19, 17, buf, 1);
        ui_print(7, 19, "GHOST LAP", 0); fmt_time(buf, gh_time); ui_print(19, 19, buf, 1);
        ui_print(7, 21, "LAP RECORD", 0); fmt_time(buf, lap_record[cur_track]); ui_print(19, 21, buf, 1);
    } else {
    if (champ) {
        strcpy(buf, "RACE 1 OF 4 - 00 POINTS");
        buf[5] = '1' + champ_round;
        buf[14] = race_pts >= 10 ? '0' + race_pts / 10 : ' '; buf[15] = '0' + race_pts % 10;
        if (race_pts == 1) buf[22] = 0;              /* "1 POINT" */
        ui_print(4, 13, buf, 1);
    } else ui_print(8, 13, p_place == 1 ? "YOU WIN THE CUP!" : "RACE COMPLETE", 1);
    ui_print(7, 15, "POSITION", 0); ui_print(19, 15, places[p_place - 1], 1);
    ui_print(7, 17, "RACE TIME", 0); fmt_time(buf, race_tenths); ui_print(19, 17, buf, 1);
    ui_print(7, 19, rec ? "LAP RECORD" : "BEST LAP", 0); fmt_time(buf, best_lap); ui_print(19, 19, buf, 1);
    ui_print(7, 21, "TAKEDOWNS", 0); buf[0] = '0' + hits_dealt / 10 % 10; buf[1] = '0' + hits_dealt % 10; buf[2] = 0; ui_print(19, 21, buf, 1);
    }
    SMS_displayOn();
    music_start(SONG_MENU);
    game_state = ST_RESULTS;
    wait_press();
    if (!champ) sound_stop();
}

/* championship table after each round; the last one crowns the champion */
static void standings_screen(void)
{
    char buf[24];
    unsigned char i, j, t, ord[NOPP + 1], last = champ_round == NTRACKS - 1, you = 0;
    for (i = 0; i < NOPP + 1; i++) ord[i] = i;
    for (i = 1; i < NOPP + 1; i++)                   /* most points first; you win ties */
        for (j = i; j && (champ_pts[ord[j]] > champ_pts[ord[j - 1]] ||
                         (champ_pts[ord[j]] == champ_pts[ord[j - 1]] && ord[j] == PLAYER)); j--) {
            t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t;
        }
    for (i = 0; i < NOPP + 1; i++) if (ord[i] == PLAYER) you = i;
    load_title_screen();
    for (i = 11; i < 23; i++) ui_print(4, i, "                        ", 0);
    if (last) ui_print(you ? 9 : 8, 12, you ? "FINAL STANDINGS" : "YOU ARE CHAMPION!", 1);
    else { strcpy(buf, "STANDINGS AFTER 1 OF 4"); buf[16] = '1' + champ_round; ui_print(5, 12, buf, 1); }
    for (i = 0; i < NOPP + 1; i++) {
        t = ord[i];
        ui_print(8, 14 + i * 2, places[i], t == PLAYER);
        ui_print(13, 14 + i * 2, pilot_name[t], t == PLAYER);
        buf[0] = champ_pts[t] >= 10 ? '0' + champ_pts[t] / 10 : ' ';
        buf[1] = '0' + champ_pts[t] % 10; buf[2] = 0;
        ui_print(21, 14 + i * 2, buf, t == PLAYER);
    }
    if (last && champ_pts[PLAYER] > cup_best) { cup_best = champ_pts[PLAYER]; save_header(); }
    SMS_displayOn();
    game_state = ST_STANDINGS;
    if (last) { beep(you ? 72 : 84, 30); }
    wait_press();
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
            if (tt_mode) ghost_frame();
            else if (frame_no & 1) {            /* odd: rivals + projectiles */
                opp_move(); opp_think(); if (!tight) proj_update();
                if (!(frame_no & 2)) compute_place();
                if ((frame_no & 7) == 1) opp_weapons();
            }                                   /* even: full sprite redraw */
            race_draw = 1;
        } else if (game_state == ST_FINISHED) {
            player_physics(1);
            if (tt_mode) { gh_on = 0; }
            else if (frame_no & 1) { opp_move(); opp_think(); if (!tight) proj_update(); }
            race_draw = 1;
            if (state_timer > 150) break;
        }

        load_side();
        if (race_draw && (frame_no & 1)) { draw_player_only(); if (!tight) draw_weapons(); }
        else if (race_draw && tight) { draw_player_only(); deferred++; }   /* heavy video step: rivals wait a frame */
        else draw_ships();
        race_draw = 0;
        sound_frame(game_state != ST_COUNTDOWN || p_speed);

        SMS_waitForVBlank();
        frame_no++;
        spr_to_sat();
        if (p_shield) {                       /* shield: the craft glows cyan/white */
            unsigned char c = (frame_no & 4) ? 0x3C : 0x3F;
            SMS_setSpritePaletteColor(5, c); SMS_setSpritePaletteColor(6, c);
            shield_glow = 1;
        } else if (shield_glow) {
            SMS_setSpritePaletteColor(5, spr_pal[5]); SMS_setSpritePaletteColor(6, spr_pal[6]);
            shield_glow = 0;
        }
        /* the camera trails the ship by SHIP_D metres; step at most 1 m/frame */
        target = p_pos >= SHIP_D ? p_pos - SHIP_D : p_pos + lap_len - SHIP_D;
        if (target != cam_pos) advance_camera();
        draw_hud();
        /* how much of the frame did the video step eat? */
        { unsigned char v = VCounter; tight = v >= TIGHT_LINE && v < 0xC0;
        /* a loop that spanned more than one frame = an overrun */
        if ((unsigned int)(vbl_count - last_vbl) > 1) { late_frames++; late_odd += frame_no & 1;
            } }
        last_vbl = vbl_count;
    }
}

void main(void)
{
    SMS_useFirstHalfTilesforSprites(1);
    SMS_setSpriteMode(SPRITEMODE_NORMAL);
    SMS_setFrameInterruptHandler(&frame_isr);
    sound_stop();
    save_load();
    for (;;) {
        game_state = ST_TITLE;
        title_screen();
        if (!track_select()) continue;
        if (champ) {                         /* the four circuits in order */
            unsigned char keep = cur_track;
            memset(champ_pts, 0, sizeof champ_pts);
            for (champ_round = 0; champ_round < NTRACKS; champ_round++) {
                cur_track = champ_round;
                race();
                results_screen();
                standings_screen();
            }
            cur_track = keep;
        } else {
            race();
            results_screen();
        }
    }
}

SMS_EMBED_SEGA_ROM_HEADER(9999, 0);
SMS_EMBED_SDSC_HEADER_AUTO_DATE(1, 0, "Claude", "FLUXLINE",
                                "Anti-gravity racer: pre-rendered 3D track and ships");
