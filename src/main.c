/* ===========================================================================
 * FLUXLINE — an anti-gravity racer for the Sega Master System.
 *
 * The track is a pre-rendered 3D polygon circuit streamed from ROM as tile
 * a VRAM tile cache plus nametable rewrites (trackstream), indexed by the player's position along the track — the
 * simulation drives the picture, never a clock. Ships are pre-rendered 3D
 * models turned into sprites and placed on the road through a per-position
 * "sidecar" table of where the centreline lands on screen at fixed distances.
 *
 * Screen:  rows 0-1   HUD (h-scroll locked)
 *          rows 2-10  sky + mountains, h-scrolled with the camera's heading
 *          rows 11-21 the streamed 256x88 track window (scroll reset by a
 *                     line interrupt at line 86)
 *          rows 22-23 speed bar
 * ========================================================================= */
#include <string.h>
#include "SMSlib.h"
#include "trackstream.h"
#include "track_tables.h"
#include "assets.h"
#include "banks.h"

__sfr __at 0x7F PSGPort;
__sfr __at 0x7E VCounter;

#define NOPP      3
#define LAPS      3
#define WALL      (6 * 256 + 32)      /* lateral limit, 1/256 m */
#define MAXSPD    228                 /* 1/256 m per frame */
#define BOOSTSPD  255
#define WIN_Y     88                  /* screen y of the video window */
#define TRACK_MASK (TRACK_LEN - 1)

enum { ST_TITLE, ST_COUNTDOWN, ST_RACE, ST_FINISHED, ST_RESULTS };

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

volatile unsigned char vram_busy;
unsigned char sky_scroll;
unsigned int  cam_pos;        /* camera (= video) position the sprites use */

/* sidecar record for the displayed camera */
typedef struct { int x; unsigned char y, sc; } Sample;
Sample side[NSAMPLES];
unsigned int side_pos = 0xffff;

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

/* 4 bars x 16 steps, A-minor synthwave: roots and arpeggios */
static const unsigned char bar_root[8]  = { 45, 45, 41, 43, 45, 45, 48, 40 };
static const unsigned char bar_arp[8][4] = {
    {69, 72, 76, 72}, {69, 72, 76, 79}, {65, 69, 72, 69}, {67, 71, 74, 71},
    {69, 72, 76, 72}, {69, 72, 76, 81}, {67, 72, 76, 72}, {64, 68, 71, 76} };
static const unsigned char lead_line[32] = {   /* 2 bars of melody, 8th notes */
    81, 0, 79, 76, 0, 76, 79, 81,   84, 0, 83, 79, 0, 76, 74, 76,
    77, 0, 76, 72, 0, 72, 74, 76,   74, 0, 71, 68, 0, 71, 74, 76 };

unsigned char mus_on, mus_tick, mus_step, mus_bar;
unsigned char lead_att, bass_att, arp_att;
unsigned char sfx_noise, sfx_noise_att, sfx_beep;
unsigned char music_bars_lead;

static void sound_stop(void)
{
    psg_vol(0, 15); psg_vol(1, 15); psg_vol(2, 15); psg_vol(3, 15);
    mus_on = 0; sfx_noise = 0; sfx_beep = 0;
}

static void sfx_wall(void)  { sfx_noise = 12; sfx_noise_att = 3; PSGPort = 0xE0 | 0x05; }
static void sfx_boost(void) { sfx_noise = 30; sfx_noise_att = 4; PSGPort = 0xE0 | 0x04; }
static void sfx_bump(void)  { sfx_noise = 6;  sfx_noise_att = 5; PSGPort = 0xE0 | 0x06; }

static void sound_frame(unsigned char engine)
{
    /* music: ch0 lead/arp, ch1 bass */
    if (mus_on) {
        if (++mus_tick >= 7) {
            unsigned char bar, root, n;
            mus_tick = 0;
            bar = mus_bar & 7;
            root = bar_root[bar];
            n = (mus_step & 1) ? root + 12 : root;
            if ((mus_step & 3) != 3) { psg_tone(1, note_period[n]); bass_att = 3; }
            if (!sfx_beep) {
                if (music_bars_lead && (mus_bar & 8)) {
                    if (!(mus_step & 1)) {
                        n = lead_line[(((mus_bar & 3) << 3) | (mus_step >> 1)) & 31];
                        if (n) { psg_tone(0, note_period[n]); lead_att = 2; }
                    }
                } else {
                    psg_tone(0, note_period[bar_arp[bar][mus_step & 3] + ((mus_step & 8) ? 12 : 0)]);
                    lead_att = 5;
                }
            }
            if (++mus_step >= 16) { mus_step = 0; mus_bar++; }
        }
        if (!sfx_beep) psg_vol(0, lead_att);
        psg_vol(1, bass_att);
        if (lead_att < 10 && (frame_no & 1)) lead_att++;
        if (bass_att < 9 && (frame_no & 3) == 0) bass_att++;
    }
    if (sfx_beep) { sfx_beep--; if (!sfx_beep) psg_vol(0, 15); }
    /* engine whine on ch2 */
    if (engine) {
        unsigned int per = 760 - (p_speed << 1) - (p_speed >> 1);
        if (boost_timer) per -= (frame_no & 2) ? 24 : 0;
        psg_tone(2, per);
        psg_vol(2, 10);
    } else psg_vol(2, 15);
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
unsigned char split_missed, split_misses;
unsigned int late_frames;
volatile unsigned int vbl_count;
static void frame_isr(void) { vbl_count++; }

unsigned int line_irqs;
static void line_isr(void)
{
    line_irqs++;
    /* window + bottom rows always sit at scroll 0; sky scroll is set in VBlank.
     * Never touch the VDP while the main thread is mid-transfer (shared
     * address latch) -- the main loop applies a missed split itself. */
    if (!vram_busy) INLINE_SMS_setBGScrollX(0);
    else split_missed = 1;
}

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
    SMS_disableLineInterrupt();
    SMS_VDPturnOffFeature(VDPFEATURE_LOCKHSCROLL);
    SMS_setBGScrollX(0);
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
static void load_side(unsigned int pos)
{
    if (pos == side_pos) return;
    side_pos = pos;
    SMS_mapROMBank(SIDE_BANK0 + (pos >> 7));
    memcpy(side, (const void *)(0x8000 + ((pos & 127) << 7) + 8), sizeof side);
}

/* project a point d metres (+frac/256) ahead of the camera, lateral lat (1/256 m) */
int pj_x, pj_y;
unsigned char pj_sc;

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

/* nearest sidecar sample for distance d; lateral offset scaled by the
 * road's px-per-metre at that distance */
static unsigned char project(unsigned char d, int lat)
{
    Sample *sp;
    unsigned char k, l8;
    unsigned int off;
    if (d < 7 || d >= 112) return 0;
    k = d_k[d];
    if (d_t[d] >= 8) k++;
    sp = &side[k];
    pj_x = sp->x; pj_y = sp->y; pj_sc = sp->sc;
    /* lat (1/256 m) -> 1/8 m units; px = lat8 * sc(px/m*4) / 32 */
    if (lat >= 0) {
        l8 = (unsigned char)((unsigned int)lat >> 5);
        off = umul8(l8, pj_sc);
        pj_x += (int)(off >> 5);
    } else {
        l8 = (unsigned char)((unsigned int)(-lat) >> 5);
        off = umul8(l8, pj_sc);
        pj_x -= (int)(off >> 5);
    }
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
    unsigned char c, bx, by, xx, n;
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
        dd = (opp[i].pos - cam_pos) & TRACK_MASK;
        if (dd >= 7 && dd < 112) { ds_d[n] = (unsigned char)dd; ds_w[n] = i; n++; }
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
            kind = d < 21 ? 1 : d < 38 ? 2 : 3;
            tile = opp_tile[w][kind - 1];
        }
        if (!project(d, lat)) continue;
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
    if (pl_cnt != 8 || !project(SHIP_D, p_lat)) { draw_ships(); return; }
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
    unsigned char x, y;
    static const unsigned char skyrow[7] = {0, 0, 1, 2, 3, 4, 4};
    for (y = 0; y < 24; y++) {
        SMS_setNextTileatXY(0, y);
        for (x = 0; x < 32; x++) {
            if (y >= 2 && y <= 8)        SMS_setTile(SKY0 + skyrow[y - 2]);
            else if (y == 9 || y == 10)  SMS_setTile(MTN0 + (y - 9) * 8 + (x & 7));
            else if (y >= WIN_TILE_Y && y < WIN_TILE_Y + VID_TH) SMS_setTile(0);
            else SMS_setTile(0);
        }
    }
}

static void place_grid(void)
{
    static const signed char lanes[NOPP] = { -1, 1, 0 };
    static const unsigned char bases[NOPP] = { 246, 240, 233 };
    unsigned char i;
    for (i = 0; i < NOPP; i++) {
        opp[i].pos = TRACK_LEN - 8 - 7 * i;
        opp[i].frac = 0; opp[i].lap = 0;
        opp[i].speed = 0;
        opp[i].lat = (i & 1) ? 768 : -768;
        opp[i].base = bases[i];
        opp[i].lane_off = lanes[i] * 300;
        opp[i].boost = 0;
    }
    p_pos = TRACK_LEN - 29; p_frac = 0; p_speed = 0;
    p_lat = 768; p_latv = 0; p_lap = 0;
    boost_timer = 0; shake = 0; wall_hits = 0; boosts_taken = 0;
    t_sub = t_tenth = t_sec = t_min = 0;
    lap_tenths = 0; best_lap = 0xffff; race_tenths = 0;
    steer_frame = 1; p_place = 4;
}

static void enter_race(void)
{
    static const unsigned char zero_tile[32] = {0};
    SMS_displayOff();
    SMS_disableLineInterrupt();
    SMS_setBGScrollX(0);
    SMS_loadBGPalette(race_bg_pal);
    SMS_loadSpritePalette(spr_pal);
    SMS_loadTiles(race_tiles, 0, RACE_TILES * 32);
    (void)zero_tile;
    build_race_tilemap();
    place_grid();
    cam_pos = (p_pos - SHIP_D) & TRACK_MASK;     /* == VID_START */
    ts_load_start();
    side_pos = 0xffff;
    load_side(cam_pos);
    sky_scroll = track_scroll[cam_pos];
    SMS_VDPturnOnFeature(VDPFEATURE_LOCKHSCROLL);
    SMS_setBGScrollX(sky_scroll);
    hud_reset();
    hud_print(1, 0, "LAP");
    hud_print(11, 0, "POS");
    draw_ships();
    spr_to_sat();
    SMS_setLineCounter(86);
    SMS_enableLineInterrupt();
    SMS_setBackdropColor(0);
    SMS_displayOn();
    game_state = ST_COUNTDOWN;
    countdown = 4;
    state_timer = 0;
    mus_on = 0;
}

/* ---------------------------------------------------------------- simulation */
static unsigned int progress(unsigned char lap, unsigned int pos)
{
    return ((unsigned int)(unsigned char)(lap << 3) << 8) + pos;
}

static void check_pads(unsigned int pos, int lat, unsigned char *boost, unsigned int *speed, unsigned char is_player)
{
    unsigned char k = pad_zone[pos >> 3];
    if (!k) return;
    k--;
    {
        if ((unsigned int)(pos - pad_pos[k]) < PAD_LEN) {
            int dl = lat - (pad_lat[k] << 4);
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
    unsigned int old = p_pos, adv;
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
    q = track_curv[p_pos];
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
    p_pos = (p_pos + (adv >> 8)) & TRACK_MASK;
    if (p_pos < old) {                    /* crossed the line */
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
        q = track_curv[(co.pos + 24) & TRACK_MASK];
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
        if (pad_zone[co.pos >> 3]) check_pads(co.pos, co.lat, &co.boost, &co.speed, 0);
        old = co.pos;
        adv = co.frac + (co.speed << 1);      /* AI ticks at 30 Hz: double step */
        co.frac = (unsigned char)adv;
        co.pos = (co.pos + (adv >> 8)) & TRACK_MASK;
        if (co.pos < old) co.lap++;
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
    ui_print(5, 23, "3 LAPS - NEON CAUSEWAY", 0);
    SMS_displayOn();
    mus_on = 1; mus_bar = 0; mus_step = 0; music_bars_lead = 1;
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
    ui_print(8, 12, p_place == 1 ? "YOU WIN THE CUP!" : "RACE COMPLETE", 1);
    ui_print(7, 14, "POSITION", 0); ui_print(19, 14, places[p_place - 1], 1);
    ui_print(7, 16, "RACE TIME", 0); fmt_time(buf, race_tenths); ui_print(19, 16, buf, 1);
    ui_print(7, 18, "BEST LAP", 0); fmt_time(buf, best_lap); ui_print(19, 18, buf, 1);
    ui_print(7, 20, "WALL HITS", 0); buf[0] = '0' + wall_hits / 10 % 10; buf[1] = '0' + wall_hits % 10; buf[2] = 0; ui_print(19, 20, buf, 1);
    SMS_displayOn();
    mus_on = 1; mus_bar = 0; mus_step = 0; music_bars_lead = 0;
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
                if (countdown) beep(72, 10); else { beep(84, 24); game_state = ST_RACE; mus_on = 1; mus_bar = 0; mus_step = 0; music_bars_lead = 1; }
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

        cam_pos = (VID_START + ts_step) & TRACK_MASK;
        load_side(cam_pos);
        if (race_draw && (frame_no & 1)) draw_player_only(); else draw_ships();
        race_draw = 0;
        {   /* mountains follow the camera heading, with sub-metre smoothing */
            unsigned char s0 = track_scroll[cam_pos];
            signed char ds = (signed char)(track_scroll[(cam_pos + 1) & TRACK_MASK] - s0);
            sky_scroll = s0 + (signed char)((ds * (int)p_frac) >> 8);
        }
        sound_frame(game_state != ST_COUNTDOWN || p_speed);
        if (VCounter >= 0xC0) late_frames++;     /* logic overran into VBlank */
        SMS_waitForVBlank();
        frame_no++;
        vram_busy = 1;
        SMS_setBGScrollX(sky_scroll);
        spr_to_sat();
        target = progress(p_lap, p_pos) - (SHIP_D + VID_START);
        if (target > ts_step && ts_step < VID_STEPS - 1) ts_apply();
        draw_hud();
        vram_busy = 0;
        if (split_missed) {          /* line IRQ fired while we were busy */
            split_missed = 0; split_misses++;
            if (VCounter < 0xC0) SMS_setBGScrollX(0);
        }
    }
}

void main(void)
{
    SMS_useFirstHalfTilesforSprites(1);
    SMS_setSpriteMode(SPRITEMODE_NORMAL);
    SMS_setLineInterruptHandler(&line_isr);
    SMS_setFrameInterruptHandler(&frame_isr);
    sound_stop();
    for (;;) {
        game_state = ST_TITLE;
        title_screen();
        race();
        results_screen();
    }
}

SMS_EMBED_SEGA_ROM_HEADER(9999, 0);
SMS_EMBED_SDSC_HEADER_AUTO_DATE(1, 0, "Claude", "FLUXLINE",
                                "Anti-gravity racer: pre-rendered 3D track and ships");
