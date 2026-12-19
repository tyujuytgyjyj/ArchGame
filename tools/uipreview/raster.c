/* Software rasterizer for the UI layer: draws the triangle list and image quads that Game/Ui emit, sampling the
 * same shared font atlas and logo texture the D3D11 renderer samples (R8 atlas: rgb = vertex colour,
 * a = vertex alpha * atlas.r; logo pass: rgb = tex.rgb * colour, a = tex.a * alpha), standard alpha blending,
 * pixel-centre sampling with the top-left fill rule, bilinear clamp filtering.
 * It is NOT a GPU capture and has no 3D scene behind it: the backdrop is a flat placeholder gradient.
 *   uiraster <atlas.r8> <logo.rgba> <in.uiv> <in.logos|-> <out.ppm> [backdrop 0..2]
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float x, y, u, v; uint32_t c; } V;
static int AW, AH, LW = 512, LH = 214;
static uint8_t* atlas;
static uint8_t* logo;
static float* img;   /* RGB float */
static int W, H;

static float atl(float u, float v) {
    float x = u * AW - 0.5f, y = v * AH - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int xs[2] = {x0, x0 + 1}, ys[2] = {y0, y0 + 1};
    float acc = 0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            int xx = xs[i] < 0 ? 0 : xs[i] >= AW ? AW - 1 : xs[i];
            int yy = ys[j] < 0 ? 0 : ys[j] >= AH ? AH - 1 : ys[j];
            acc += atlas[yy * AW + xx] * (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
        }
    return acc / 255.0f;
}
static void logoTex(float u, float v, float* o) {
    float x = u * LW - 0.5f, y = v * LH - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    o[0] = o[1] = o[2] = o[3] = 0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            int xx = x0 + i, yy = y0 + j;
            xx = xx < 0 ? 0 : xx >= LW ? LW - 1 : xx;
            yy = yy < 0 ? 0 : yy >= LH ? LH - 1 : yy;
            float wgt = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            for (int k = 0; k < 4; ++k) o[k] += logo[(yy * LW + xx) * 4 + k] * wgt / 255.0f;
        }
}
static void blend(int x, int y, float r, float g, float b, float a) {
    float* p = &img[((size_t)y * W + x) * 3];
    p[0] = r * a + p[0] * (1 - a);
    p[1] = g * a + p[1] * (1 - a);
    p[2] = b * a + p[2] * (1 - a);
}
static int topLeft(float dx, float dy) { return (dy < 0) || (dy == 0 && dx > 0); }

/* mode 0: vertex pass (atlas), 1: logo pass sampling the logo, 2: logo pass sampling the atlas region [v0,v1) */
static void tri(const V* a, const V* b, const V* c, int mode, float vbase, float vscale) {
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (area == 0) return;
    const V *p0 = a, *p1 = b, *p2 = c;
    if (area < 0) { p1 = c; p2 = b; area = -area; }
    float minx = fminf(p0->x, fminf(p1->x, p2->x)), maxx = fmaxf(p0->x, fmaxf(p1->x, p2->x));
    float miny = fminf(p0->y, fminf(p1->y, p2->y)), maxy = fmaxf(p0->y, fmaxf(p1->y, p2->y));
    int x0 = (int)fmaxf(0, floorf(minx - 0.5f)), x1 = (int)fminf(W - 1, ceilf(maxx + 0.5f));
    int y0 = (int)fmaxf(0, floorf(miny - 0.5f)), y1 = (int)fminf(H - 1, ceilf(maxy + 0.5f));
    float ex[3] = {p2->x - p1->x, p0->x - p2->x, p1->x - p0->x}, ey[3] = {p2->y - p1->y, p0->y - p2->y, p1->y - p0->y};
    const V* org[3] = {p1, p2, p0};
    int tl[3];
    for (int k = 0; k < 3; ++k) tl[k] = topLeft(ex[k], ey[k]);
    float inv = 1.0f / area;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            float px = x + 0.5f, py = y + 0.5f, w[3];
            int ok = 1;
            for (int k = 0; k < 3; ++k) {
                w[k] = ex[k] * (py - org[k]->y) - ey[k] * (px - org[k]->x);
                if (w[k] < 0 || (w[k] == 0 && !tl[k])) { ok = 0; break; }
            }
            if (!ok) continue;
            float l0 = w[0] * inv, l1 = w[1] * inv, l2 = w[2] * inv;
            float u = l0 * p0->u + l1 * p1->u + l2 * p2->u, v = l0 * p0->v + l1 * p1->v + l2 * p2->v;
            float ca = (l0 * (p0->c >> 24) + l1 * (p1->c >> 24) + l2 * (p2->c >> 24)) / 255.0f;
            float cr = (l0 * (p0->c & 255) + l1 * (p1->c & 255) + l2 * (p2->c & 255)) / 255.0f;
            float cg = (l0 * ((p0->c >> 8) & 255) + l1 * ((p1->c >> 8) & 255) + l2 * ((p2->c >> 8) & 255)) / 255.0f;
            float cb = (l0 * ((p0->c >> 16) & 255) + l1 * ((p1->c >> 16) & 255) + l2 * ((p2->c >> 16) & 255)) / 255.0f;
            if (mode == 0) blend(x, y, cr, cg, cb, ca * atl(u, v));
            else if (mode == 1) { float t[4]; logoTex(u, v, t); blend(x, y, t[0] * cr, t[1] * cg, t[2] * cb, t[3] * ca); }
            else blend(x, y, cr, cg, cb, ca * atl(u, vbase + v * vscale));
        }
}

int main(int argc, char** argv) {
    if (argc < 6) { fprintf(stderr, "usage: uiraster atlas.r8 logo.rgba in.uiv in.logos|- out.ppm [backdrop]\n"); return 2; }
    int bd = argc > 6 ? atoi(argv[6]) : 0;
    FILE* f = fopen(argv[1], "rb");
    if (!f) return 3;
    uint32_t aw, ah;
    if (fread(&aw, 4, 1, f) != 1 || fread(&ah, 4, 1, f) != 1) return 3;
    AW = (int)aw; AH = (int)ah;
    atlas = malloc((size_t)AW * AH);
    if (fread(atlas, 1, (size_t)AW * AH, f) != (size_t)AW * AH) return 3;
    fclose(f);
    logo = malloc((size_t)LW * LH * 4);
    f = fopen(argv[2], "rb");
    if (!f || fread(logo, 1, (size_t)LW * LH * 4, f) != (size_t)LW * LH * 4) return 3;
    fclose(f);
    f = fopen(argv[3], "rb");
    if (!f) return 4;
    uint32_t w, h, n;
    if (fread(&w, 4, 1, f) != 1 || fread(&h, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1) return 4;
    V* vs = malloc(sizeof(V) * (n ? n : 1));
    if (fread(vs, sizeof(V), n, f) != n) return 4;
    fclose(f);
    W = (int)w; H = (int)h;
    img = malloc(sizeof(float) * 3 * (size_t)W * H);
    for (int y = 0; y < H; ++y) {
        float t = (float)y / (float)(H - 1);
        float r, g, b;
        if (bd == 1) { r = g = b = 0.10f; }
        else if (bd == 2) { r = 0.78f; g = 0.80f; b = 0.82f; }
        else { r = 0.36f - 0.14f * t; g = 0.42f - 0.15f * t; b = 0.50f - 0.14f * t; }   /* neutral blue-grey placeholder */
        for (int x = 0; x < W; ++x) { float* p = &img[((size_t)y * W + x) * 3]; p[0] = r; p[1] = g; p[2] = b; }
    }
    for (uint32_t i = 0; i + 2 < n; i += 3) tri(&vs[i], &vs[i + 1], &vs[i + 2], 0, 0, 0);
    if (strcmp(argv[4], "-") != 0) {
        f = fopen(argv[4], "r");
        if (f) {
            int tex; float x, y, qw, qh, u0, v0, u1, v1, al; unsigned col;
            while (fscanf(f, "%d %f %f %f %f %f %f %f %f %u %f", &tex, &x, &y, &qw, &qh, &u0, &v0, &u1, &v1, &col, &al) == 11) {
                float a = al < 0 ? 0 : al > 1 ? 1 : al;
                uint32_t ca = (col & 0x00FFFFFFu) | ((uint32_t)(((col >> 24) & 255) * a) << 24);
                V q[4] = {{x, y, u0, v0, ca}, {x + qw, y, u1, v0, ca}, {x + qw, y + qh, u1, v1, ca}, {x, y + qh, u0, v1, ca}};
                if (tex == 0) { tri(&q[0], &q[1], &q[2], 1, 0, 0); tri(&q[0], &q[2], &q[3], 1, 0, 0); }
                else if (tex == 3 || tex == 4) {   /* OOBE Inter textures live inside the shared atlas */
                    float y0 = tex == 3 ? 216.0f : 344.0f, hh = tex == 3 ? 128.0f : 256.0f;
                    tri(&q[0], &q[1], &q[2], 2, y0 / AH, hh / AH); tri(&q[0], &q[2], &q[3], 2, y0 / AH, hh / AH);
                } else if (tex == 5) {
                    for (int k = 0; k < 4; ++k) { q[k].u = 0.5f; q[k].v = 604.0f / AH; }
                    tri(&q[0], &q[1], &q[2], 0, 0, 0); tri(&q[0], &q[2], &q[3], 0, 0, 0);
                } /* tex 1/2: OOBE images are not dumped - skipped */
            }
            fclose(f);
        }
    }
    f = fopen(argv[5], "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (size_t i = 0; i < (size_t)W * H * 3; ++i) {
        float v = img[i] < 0 ? 0 : img[i] > 1 ? 1 : img[i];
        fputc((int)(v * 255.0f + 0.5f), f);
    }
    fclose(f);
    return 0;
}
