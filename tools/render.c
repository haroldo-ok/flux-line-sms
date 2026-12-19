/* FLUXLINE offline track renderer.
 *
 * Rasterizes the 3D polygon track (track_tris.bin) from every camera in
 * track_cams.bin into a 256x88 window of SMS palette indices, with a z-buffer,
 * near-plane clipping and 2x2 supersampling (resolved by majority vote so the
 * output stays pure flat palette indices -- what the tile encoder wants).
 *
 *   render tris.bin cams.bin frames.bin [first last]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define W 256
#define H 88
#define SS 2
#define SW (W*SS)
#define SH (H*SS)
#define FOCAL 162.974661f
#define NEAR 0.4f
#define FAR 260.0f
#define NSEG 2048
#define GROUND 6

typedef struct { unsigned short seg; unsigned char col, far, lod, maxd; float v[9]; } Tri;
typedef struct { float x, y, z; } V3;

static Tri *tris; static int ntris;
static int *seg_start, *seg_count;
static float zbuf[SW*SH];
static unsigned char cbuf[SW*SH];

static void proj(const V3 *p, float *sx, float *sy, float *iz)
{
    float r = sqrtf(p->x*p->x + p->z*p->z);
    *iz = 1.0f / r;
    *sx = (W/2 + FOCAL * atan2f(p->x, p->z)) * SS;
    *sy = (0 - FOCAL * p->y / r) * SS;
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

/* cylindrical projection bends straight edges: subdivide big triangles */
static void tri_cyl(V3 a, V3 b, V3 c, unsigned char col, int depth)
{
    float X[3], Y[3], IZ[3];
    proj(&a, &X[0], &Y[0], &IZ[0]); proj(&b, &X[1], &Y[1], &IZ[1]); proj(&c, &X[2], &Y[2], &IZ[2]);
    float mx = fmaxf(fmaxf(X[0], X[1]), X[2]), nx = fminf(fminf(X[0], X[1]), X[2]);
    float my = fmaxf(fmaxf(Y[0], Y[1]), Y[2]), ny = fminf(fminf(Y[0], Y[1]), Y[2]);
    if (mx < 0 || nx > SW || my < 0 || ny > SH) return;
    if (depth < 7 && (mx - nx > 20*SS || my - ny > 20*SS)) {
        V3 ab = {(a.x+b.x)/2, (a.y+b.y)/2, (a.z+b.z)/2};
        V3 bc = {(b.x+c.x)/2, (b.y+c.y)/2, (b.z+c.z)/2};
        V3 ca = {(c.x+a.x)/2, (c.y+a.y)/2, (c.z+a.z)/2};
        tri_cyl(a, ab, ca, col, depth+1); tri_cyl(ab, b, bc, col, depth+1);
        tri_cyl(ca, bc, c, col, depth+1); tri_cyl(ab, bc, ca, col, depth+1);
        return;
    }
    tri_fill(X, Y, IZ, col);
}

static void raster(V3 *p, int n, unsigned char col)
{
    for (int t = 1; t + 1 < n; t++) tri_cyl(p[0], p[t], p[t+1], col, 0);
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage\n"); return 1; }
    FILE *f = fopen(argv[1], "rb");
    fread(&ntris, 4, 1, f);
    tris = malloc(sizeof(Tri) * ntris);
    for (int i = 0; i < ntris; i++) {
        fread(&tris[i].seg, 2, 1, f); fread(&tris[i].col, 1, 4, f);
        fread(tris[i].v, 4, 9, f);
    }
    fclose(f);
    /* bucket by segment */
    seg_start = calloc(NSEG, sizeof(int)); seg_count = calloc(NSEG, sizeof(int));
    for (int i = 0; i < ntris; i++) seg_count[tris[i].seg]++;
    int acc = 0;
    for (int s = 0; s < NSEG; s++) { seg_start[s] = acc; acc += seg_count[s]; }
    Tri *sorted = malloc(sizeof(Tri) * ntris);
    int *fill = calloc(NSEG, sizeof(int));
    for (int i = 0; i < ntris; i++) { int s = tris[i].seg; sorted[seg_start[s] + fill[s]++] = tris[i]; }
    free(tris); tris = sorted;

    int ncam; f = fopen(argv[2], "rb"); fread(&ncam, 4, 1, f);
    float *cams = malloc(20 * ncam); fread(cams, 20, ncam, f); fclose(f);
    int first = argc > 4 ? atoi(argv[4]) : 0, last = argc > 5 ? atoi(argv[5]) : ncam - 1;
    FILE *out = fopen(argv[3], "wb");
    unsigned char frame[W*H];
    for (int fr = first; fr <= last; fr++) {
        float cx = cams[fr*5], cy = cams[fr*5+1], cz = cams[fr*5+2], yaw = cams[fr*5+3];
        int hs = ((int*)cams)[fr*5+4];
        float fx = cosf(yaw), fz = sinf(yaw), rx = fz, rz = -fx;
        for (int i = 0; i < SW*SH; i++) { zbuf[i] = 1.0f/FAR; cbuf[i] = GROUND; }
        for (int ds = -4; ds < 190; ds++) {
            int s = ((fr + ds) % NSEG + NSEG) % NSEG;
            for (int k = 0; k < seg_count[s]; k++) {
                Tri *t = &tris[seg_start[s] + k];
                if (ds > t->maxd) continue;
                unsigned char col = ds > t->lod ? t->far : t->col;
                V3 in[3], poly[8]; int n = 0;
                for (int v = 0; v < 3; v++) {
                    float dx = t->v[v*3] - cx, dy = t->v[v*3+1] - cy, dz = t->v[v*3+2] - cz;
                    in[v].x = dx*rx + dz*rz; in[v].y = dy; in[v].z = dx*fx + dz*fz;
                }
                /* clip against z = NEAR */
                for (int v = 0; v < 3; v++) {
                    V3 a = in[v], b = in[(v+1)%3];
                    int ain = a.z >= NEAR, bin = b.z >= NEAR;
                    if (ain) poly[n++] = a;
                    if (ain != bin) {
                        float tt = (NEAR - a.z) / (b.z - a.z);
                        V3 c = { a.x + (b.x-a.x)*tt, a.y + (b.y-a.y)*tt, NEAR };
                        poly[n++] = c;
                    }
                }
                if (n >= 3) raster(poly, n, col);
            }
        }
        /* resolve 2x2 -> 1 by majority (ties: nearest-sample's colour = top-left) */
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            unsigned char s[4]; int k = 0;
            for (int yy = 0; yy < SS; yy++) for (int xx = 0; xx < SS; xx++)
                s[k++] = cbuf[(y*SS+yy)*SW + x*SS+xx];
            int best = s[0], bc = 0;
            for (int i = 0; i < 4; i++) {
                int c = 0; for (int j = 0; j < 4; j++) c += s[j] == s[i];
                if (c > bc) { bc = c; best = s[i]; }
            }
            frame[y*W + x] = best; (void)hs;   /* store in nametable space */
        }
        fwrite(frame, 1, W*H, out);
    }
    fclose(out);
    return 0;
}
