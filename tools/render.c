/* FLUXLINE offline piece renderer.
 *
 * Rasterizes every frame of every track piece (pieces_tris.bin, cameras in
 * pieces_cams.bin) into a 256x160 window of SMS palette indices.
 *  - full camera orientation (loops pitch it, corkscrews roll it)
 *  - cylindrical projection (x = f*atan2(X,Z), y = H - f*Y/r), big triangles
 *    subdivided so straight edges bend correctly
 *  - sky / ground drawn per pixel from the ray's world elevation, so it rolls
 *    and flips with the camera; a haze band at the horizon hides the draw-
 *    distance cut
 *  - only segments [k-4, k+DRAW] of the piece are drawn: the view never
 *    depends on which piece comes next
 *  - z-buffer, near-plane clipping, 2x2 supersampling resolved by majority
 *
 *   render tris.bin cams.bin frames.bin
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define W 256
#define H 160
#define HORIZON 72
#define SS 2
#define SW (W*SS)
#define SH (H*SS)
#define FOCAL 162.974661f
#define NEAR 0.4f
#define DRAW 40
#define MAXSEG 512
#define MAXPIECE 32

enum { C_SKY_TOP = 2, C_SKY_MID = 3, C_SKY_LOW = 4, C_GROUND = 5, C_HAZE = 6 };

typedef struct { unsigned short piece, seg; unsigned char col, far, lod, maxd; float v[9]; } Tri;
typedef struct { float x, y, z; } V3;

static Tri *tris; static int ntris;
static int start[MAXPIECE * MAXSEG], count[MAXPIECE * MAXSEG];
static float zbuf[SW*SH];
static unsigned char cbuf[SW*SH];

static void proj(const V3 *p, float *sx, float *sy, float *iz)
{
    float r = sqrtf(p->x*p->x + p->z*p->z);
    *iz = 1.0f / r;
    *sx = (W/2 + FOCAL * atan2f(p->x, p->z)) * SS;
    *sy = (HORIZON - FOCAL * p->y / r) * SS;
}

static void tri_fill(const float *X, const float *Y, const float *IZ, unsigned char col)
{
    float x0 = X[0], y0 = Y[0], x1 = X[1], y1 = Y[1], x2 = X[2], y2 = Y[2];
    float area = (x1-x0)*(y2-y0) - (x2-x0)*(y1-y0);
    if (fabsf(area) < 1e-6f) return;
    int minx = (int)floorf(fminf(x0, fminf(x1, x2))), maxx = (int)ceilf(fmaxf(x0, fmaxf(x1, x2)));
    int miny = (int)floorf(fminf(y0, fminf(y1, y2))), maxy = (int)ceilf(fmaxf(y0, fmaxf(y1, y2)));
    if (minx < 0) minx = 0; if (miny < 0) miny = 0;
    if (maxx > SW-1) maxx = SW-1; if (maxy > SH-1) maxy = SH-1;
    float ia = 1.0f / area;
    for (int y = miny; y <= maxy; y++) {
        float py = y + 0.5f;
        for (int x = minx; x <= maxx; x++) {
            float px = x + 0.5f;
            float w0 = ((x1-px)*(y2-py) - (x2-px)*(y1-py)) * ia;
            float w1 = ((x2-px)*(y0-py) - (x0-px)*(y2-py)) * ia;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            float z = w0*IZ[0] + w1*IZ[1] + w2*IZ[2];
            int o = y*SW + x;
            if (z > zbuf[o]) { zbuf[o] = z; cbuf[o] = col; }
        }
    }
}

static void tri_cyl(V3 a, V3 b, V3 c, unsigned char col, int depth)
{
    float X[3], Y[3], IZ[3];
    proj(&a, &X[0], &Y[0], &IZ[0]); proj(&b, &X[1], &Y[1], &IZ[1]); proj(&c, &X[2], &Y[2], &IZ[2]);
    float mx = fmaxf(fmaxf(X[0], X[1]), X[2]), nx = fminf(fminf(X[0], X[1]), X[2]);
    float my = fmaxf(fmaxf(Y[0], Y[1]), Y[2]), ny = fminf(fminf(Y[0], Y[1]), Y[2]);
    if (mx < 0 || nx > SW || my < 0 || ny > SH) return;
    if (depth < 8 && (mx - nx > 20*SS || my - ny > 20*SS)) {
        V3 ab = {(a.x+b.x)/2, (a.y+b.y)/2, (a.z+b.z)/2};
        V3 bc = {(b.x+c.x)/2, (b.y+c.y)/2, (b.z+c.z)/2};
        V3 ca = {(c.x+a.x)/2, (c.y+a.y)/2, (c.z+a.z)/2};
        tri_cyl(a, ab, ca, col, depth+1); tri_cyl(ab, b, bc, col, depth+1);
        tri_cyl(ca, bc, c, col, depth+1); tri_cyl(ab, bc, ca, col, depth+1);
        return;
    }
    tri_fill(X, Y, IZ, col);
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: render tris cams frames\n"); return 1; }
    FILE *f = fopen(argv[1], "rb");
    fread(&ntris, 4, 1, f);
    Tri *raw = malloc(sizeof(Tri) * ntris);
    for (int i = 0; i < ntris; i++) {
        fread(&raw[i].piece, 2, 1, f); fread(&raw[i].seg, 2, 1, f);
        fread(&raw[i].col, 1, 4, f); fread(raw[i].v, 4, 9, f);
    }
    fclose(f);
    for (int i = 0; i < ntris; i++) count[raw[i].piece * MAXSEG + raw[i].seg]++;
    int acc = 0;
    for (int b = 0; b < MAXPIECE * MAXSEG; b++) { start[b] = acc; acc += count[b]; }
    tris = malloc(sizeof(Tri) * ntris);
    int *fill = calloc(MAXPIECE * MAXSEG, sizeof(int));
    for (int i = 0; i < ntris; i++) { int b = raw[i].piece * MAXSEG + raw[i].seg; tris[start[b] + fill[b]++] = raw[i]; }

    int ncam; f = fopen(argv[2], "rb"); fread(&ncam, 4, 1, f);
    FILE *out = fopen(argv[3], "wb");
    static unsigned char frame[W*H];
    for (int fr = 0; fr < ncam; fr++) {
        unsigned short pk[2]; float c[12];
        fread(pk, 2, 2, f); fread(c, 4, 12, f);
        int piece = pk[0], k = pk[1];
        V3 pos = {c[0], c[1], c[2]}, rt = {c[3], c[4], c[5]}, up = {c[6], c[7], c[8]}, fw = {c[9], c[10], c[11]};
        /* sky / ground per (sub)pixel from the ray's world elevation */
        for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++) {
            float th = ((x + 0.5f) / SS - W/2) / FOCAL;
            float cy = -(((y + 0.5f) / SS) - HORIZON) / FOCAL;
            float cx = sinf(th), cz = cosf(th);
            float wy = cx*rt.y + cy*up.y + cz*fw.y;
            float n = sqrtf(cx*cx + cy*cy + cz*cz);
            float e = wy / n;
            unsigned char col = e > 0.34f ? C_SKY_TOP : e > 0.12f ? C_SKY_MID : e > 0.0f ? C_SKY_LOW
                              : e > -0.085f ? C_SKY_LOW : C_GROUND;   /* horizon glow runs down into the draw-distance cut */
            cbuf[y*SW + x] = col; zbuf[y*SW + x] = 0.0f;
        }
        for (int ds = -4; ds < DRAW; ds++) {   /* segments [k-4, k+DRAW) */
            int s = k + ds;
            if (s < 0 || s >= MAXSEG) continue;
            int b = piece * MAXSEG + s;
            for (int q = 0; q < count[b]; q++) {
                Tri *t = &tris[start[b] + q];
                if (ds > t->maxd) continue;
                unsigned char col = ds > t->lod ? t->far : t->col;
                V3 in[3], poly[8]; int n = 0;
                for (int v = 0; v < 3; v++) {
                    float dx = t->v[v*3] - pos.x, dy = t->v[v*3+1] - pos.y, dz = t->v[v*3+2] - pos.z;
                    in[v].x = dx*rt.x + dy*rt.y + dz*rt.z;
                    in[v].y = dx*up.x + dy*up.y + dz*up.z;
                    in[v].z = dx*fw.x + dy*fw.y + dz*fw.z;
                }
                for (int v = 0; v < 3; v++) {
                    V3 a = in[v], bb = in[(v+1)%3];
                    int ain = a.z >= NEAR, bin = bb.z >= NEAR;
                    if (ain) poly[n++] = a;
                    if (ain != bin) {
                        float tt = (NEAR - a.z) / (bb.z - a.z);
                        V3 cc = { a.x + (bb.x-a.x)*tt, a.y + (bb.y-a.y)*tt, NEAR };
                        poly[n++] = cc;
                    }
                }
                for (int tt = 1; tt + 1 < n; tt++) tri_cyl(poly[0], poly[tt], poly[tt+1], col, 0);
            }
        }
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            unsigned char s[4]; int kk = 0;
            for (int yy = 0; yy < SS; yy++) for (int xx = 0; xx < SS; xx++)
                s[kk++] = cbuf[(y*SS+yy)*SW + x*SS+xx];
            int best = s[0], bc = 0;
            for (int i = 0; i < 4; i++) {
                int cn = 0; for (int j = 0; j < 4; j++) cn += s[j] == s[i];
                if (cn > bc) { bc = cn; best = s[i]; }
            }
            frame[y*W + x] = best;
        }
        fwrite(frame, 1, W*H, out);
    }
    fclose(out); fclose(f);
    return 0;
}
