// A picture of a dancer's 3D model on COLLECTION's plain blue background -> a black and white portrait with a
// pattern behind it, in the style of those in Persona 5's main menu. Used by tools/dev/portraits.py.
//
//   portrait_ink RGB WIDTH HEIGHT OUT DANCER X Y SIZE [name=value...]
//
// RGB is raw 24-bit; X, Y and SIZE are the part of it to use. OUT gets 1024 x 1024 bytes: 0 clear, 1 black, 2 white.
//
// Every area becomes all black or all white first (skin, hair, cloth). The models have drawn lines of their own, thin
// and pointed; those are found as what is darker than its own area and stay: black on white, white on black. Nothing is
// smoothed or rounded, which made earlier versions look like a filter. All work is done at twice the size.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { N = 1024 };
#define PI 3.14159265f
static float len(float x, float y) { return sqrtf(x * x + y * y); }
static void turn(float *x, float *y, float deg) {
    float a = deg * PI / 180, c = cosf(a), s = sinf(a), t = *x * c + *y * s;
    *y = *y * c - *x * s;
    *x = t;
}
static float wrap(float v, float p) { return v - p * floorf(v / p + .5f); }
static float hash(int n) {
    n = (n << 13) ^ n;
    return ((n * (n * n * 15731 + 789221) + 1376312589) & 0x7fffffff) / 2147483648.f;
}
static float heart(float x, float y) { // ~distance scale: <1 inside
    y = -y + .1f;
    x = fabsf(x) * 1.15f;
    y -= .62f * sqrtf(x);
    return len(x, y * 1.05f);
}
static int pattern(int id, float u, float v) { // u,v 0..1
    float x = u - .55f, y = v - .42f, d = len(x, y), t;
    switch (id) {
    case 101: {
        x = u - .53f, y = v - .44f, d = len(x, y) / .8f;
        t = fmodf(atan2f(x, -y) * 180 / PI + 360, 360);
        float q = fmodf(t, 30), q6 = fmodf(t, 6);
        q = fminf(q, 30 - q) * PI / 180 * d;
        q6 = fminf(q6, 6 - q6) * PI / 180 * d;
        return d < .27f || (d > .325f && d < .342f) || (d > .435f && d < .455f) ||
               (d > .355f && d < .42f && q < ((int)roundf(t / 30) % 3 ? .007f : .013f)) ||
               (d > .40f && d < .42f && q6 < .003f);
    }
    case 102: {
        static const float h[][4] = {{-.02f, -.04f, .40f, -12},
                                     {.30f, -.26f, .13f, 18},
                                     {-.36f, .20f, .15f, -24},
                                     {.34f, .18f, .10f, 14},
                                     {-.33f, -.27f, .08f, -20}};
        for (int i = 0; i < 5; i++) {
            float a = x - h[i][0], b = y - h[i][1];
            turn(&a, &b, h[i][3]);
            float k = heart(a / h[i][2], b / h[i][2]);
            if (k < 1) return k > .88f || (k < .78f && k > .66f) || k < .56f;
        }
        return 0;
    }
    case 103: {
        static const float b[][4] = {{-.03f, .02f, .50f, -10},
                                     {-.40f, -.28f, .17f, 14},
                                     {.36f, -.32f, .15f, 22},
                                     {.40f, .20f, .13f, -16},
                                     {-.42f, .30f, .12f, 30}};
        for (int i = 0; i < 5; i++) {
            float a = x - b[i][0], c = y - b[i][1];
            turn(&a, &c, b[i][3]);
            // how far out a point is, 1 = on the edge of a star with five points
            t = fabsf(wrap(atan2f(a, -c), 2 * PI / 5));
            const float r = len(a, c) / b[i][2], k = r * (cosf(t) + sinf(t) * 1.55f);
            if (k < 1) return k > .87f || (k < .76f && k > .62f) || k < .50f;
        }
        return 0;
    }
    case 104: {
        static const float z[][2] = {{.10f, -.5f},  {-.16f, .05f}, {-.01f, .05f}, {-.12f, .5f},
                                     {.20f, -.08f}, {.05f, -.08f}, {.20f, -.5f}};
        static const float b[][4] = {
            {-.10f, 0, 1.0f, 14}, {.30f, -.12f, .55f, 8}, {-.38f, -.18f, .42f, 20}, {.36f, .28f, .34f, 14}};
        for (int i = 0; i < 4; i++) {
            float a = (x - b[i][0]) / b[i][2], c = (y - b[i][1]) / b[i][2];
            turn(&a, &c, b[i][3]);
            int in = 0;
            for (int j = 0, k = 6; j < 7; k = j++)
                if ((z[j][1] > c) != (z[k][1] > c) &&
                    a < (z[k][0] - z[j][0]) * (c - z[j][1]) / (z[k][1] - z[j][1]) + z[j][0])
                    in = !in;
            if (in) return 1;
        }
        return 0;
    }
    case 105: {
        static const float f[][4] = {{-.02f, -.02f, .46f, 8},
                                     {-.38f, .28f, .15f, 20},
                                     {.34f, -.32f, .13f, 0},
                                     {-.36f, -.32f, .11f, 12},
                                     {.38f, .30f, .12f, 25}};
        for (int i = 0; i < 5; i++) {
            float a = x - f[i][0], b = y - f[i][1], r = f[i][2];
            d = len(a, b) / r;
            if (d > 1) continue;
            t = wrap(atan2f(a, -b) * 180 / PI + f[i][3], 60) * PI / 180;
            float p = d * cosf(t), q = fabsf(d * sinf(t)), w = i ? .06f : .030f;
            if (q < w) return 1;
            if (i && q < .30f && fabsf(q * .9f - (p - .45f)) < w * 1.1f) return 1;
            if (i) continue;
            if (d < .24f && d > .18f) return 1;
            for (int k = 0; k < 3; k++) {
                float p0 = .38f + .2f * k, l = .20f - .045f * k, e = q - (p - p0);
                if (q < l && fabsf(e) < w * 1.3f) return 1;
            }
        }
        return 0;
    }
    case 106: {
        turn(&x, &y, -14);
        for (int i = -5; i <= 5; i++) {
            float amp = .075f * expf(-i * i * .02f) * (1 + .5f * sinf(x * 5 + i)),
                  c = i * .085f + amp * sinf(x * 15 + i * .35f);
            if (fabsf(y - c) < .006f + .017f * (.5f + .5f * sinf(x * 6 + i * 1.3f))) return 1;
        }
        return 0;
    }
    case 107: {
        static const float g[][5] = {{-.17f, -.12f, .27f, 16, 0},
                                     {.25f, -.27f, .15f, 10, 9},
                                     {.29f, .16f, .20f, 12, 4},
                                     {-.36f, .27f, .14f, 10, 3}};
        for (int i = 0; i < 4; i++) {
            float a = x - g[i][0], b = y - g[i][1], r = len(a, b) / g[i][2];
            t = atan2f(a, -b) * g[i][3] + g[i][4];
            float e = 1 - .09f + .09f * fmaxf(-1, fminf(1, 3 * cosf(t)));
            if (r < e)
                return r > .72f || (r < .62f && r > .24f && fabsf(sinf(atan2f(a, -b) * 2.5f + i)) * r < .13f) ||
                       (r < .36f && r > .17f);
        }
        return 0;
    }
    case 108: {
        float a = x, b = y;
        turn(&a, &b, 20);
        float r = d;
        if (r > .52f + .03f * hash((int)floorf(a / .075f) * 7 + (int)floorf(b / .075f) * 31)) return 0;
        return ((int)floorf(a / .075f) + (int)floorf(b / .075f)) & 1;
    }
    case 111: {
        static const float c[][4] = {{-.33f, -.22f, .20f, -24},
                                     {.27f, -.26f, .19f, 16},
                                     {-.34f, .22f, .18f, 14},
                                     {.33f, .17f, .20f, -14},
                                     {-.03f, -.34f, .15f, -4}};
        for (int i = 0; i < 5; i++) {
            float a = (x - c[i][0]) / c[i][2], b = (y - c[i][1]) / c[i][2];
            turn(&a, &b, c[i][3]);
            a = fabsf(a);
            b = fabsf(b);
            if (a < .62f && b < 1) {
                if (a > .54f || b > .92f) return 1;
                if (a > .48f || b > .86f) return 0;
                float k = powf(a, .6f) + powf(b * .62f, .6f);
                return !(k < .62f && k > .0f) || len(a, b) < .1f;
            }
        }
        return 0;
    }
    }
    return 0;
}

static float noise(float x, float y, int seed) { // smooth, 0..1
    int a = (int)floorf(x), b = (int)floorf(y);
    float u = x - a, v = y - b;
    u = u * u * (3 - 2 * u);
    v = v * v * (3 - 2 * v);
#define R(i, j) hash((a + i) * 374761 + (b + j) * 668265 + seed * 9973)
    return (R(0, 0) * (1 - u) + R(1, 0) * u) * (1 - v) + (R(0, 1) * (1 - u) + R(1, 1) * u) * v;
}
static int rough(int id, float u, float v, float k) { // the pattern as if printed with a worn stamp and too little ink
    float du = (noise(u * 70, v * 70, id) - .5f) * .0035f + (noise(u * 220, v * 220, id + 1) - .5f) * .002f,
          dv = (noise(u * 70, v * 70, id + 2) - .5f) * .0035f + (noise(u * 220, v * 220, id + 3) - .5f) * .002f;
    float x = (u + du - .55f) / k + .55f, y = (v + dv - .42f) / k + .42f;
    if (!pattern(id, x, y)) return 0;
    float a = u * .85f - v * .53f, b = u * .53f + v * .85f; // scratches run one way
    float worn = .55f * noise(a * 150, b * 9, id + 4) + .45f * noise(a * 330, b * 22, id + 5),
          where = .6f * noise(u * 5, v * 5, id + 6) + .4f * noise(u * 13, v * 13, id + 7);
    float out = len(u - .55f, (v - .45f) * 1.05f); // fades to the outside
    return worn + .30f > where * .95f + fmaxf(0, out - .30f) * 1.5f;
}
static float smooth(float v, float lo, float hi) {
    v = fmaxf(0, fminf(1, (v - lo) / (hi - lo)));
    return v * v * (3 - 2 * v);
}
enum { S = 2, W = N * S, A = W * W };
static float *P(void) { return calloc(A, sizeof(float)); }
static float *gauss(const float *a, float sigma) { // of the W x W plane
    int r = (int)ceilf(sigma * 3);
    float *k = malloc((2 * r + 1) * sizeof *k), t = 0, *m = P(), *o = P();
    for (int i = -r; i <= r; i++) t += k[i + r] = expf(-i * i / (2 * sigma * sigma));
    for (int i = 0; i <= 2 * r; i++) k[i] /= t;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float v = 0;
            for (int i = -r; i <= r; i++) {
                int q = x + i;
                q = q < 0 ? 0 : q >= W ? W - 1 : q;
                v += k[i + r] * a[y * W + q];
            }
            m[y * W + x] = v;
        }
    for (int y = 0; y < W; y++)
        for (int i = -r; i <= r; i++) {
            int q = y + i;
            q = q < 0 ? 0 : q >= W ? W - 1 : q;
            const float *g = m + q * W;
            float K = k[i + r];
            for (int x = 0; x < W; x++) o[y * W + x] += K * g[x];
        }
    free(m);
    free(k);
    return o;
}
static int *st;
static uint8_t *seen;
// areas of value v: 'keep' decides; those that fail become 'to'
static void areas(uint8_t *m, int v, int least, int to, const uint8_t *strong, int diag) {
    memset(seen, 0, A);
    for (int i = 0; i < A; i++) {
        if (m[i] != v || seen[i]) continue;
        int p = 0, e = 0, ok = !strong;
        st[e++] = i;
        seen[i] = 1;
        while (p < e) {
            int j = st[p++], x = j % W, y = j / W;
            if (strong && strong[j]) ok = 1;
            for (int d = -1; d <= 1; d++)
                for (int c = -1; c <= 1; c++) {
                    if (!d && !c) continue;
                    if (!diag && d && c) continue;
                    int X = x + c, Y = y + d;
                    if (X < 0 || Y < 0 || X >= W || Y >= W) continue;
                    int k = Y * W + X;
                    if (m[k] == v && !seen[k]) seen[k] = 1, st[e++] = k;
                }
        }
        if (e < least || !ok)
            for (int q = 0; q < e; q++) m[st[q]] = to;
    }
}
int main(int n, char **arg) {
    int w = atoi(arg[2]), h = atoi(arg[3]), id = atoi(arg[5]);
    float cx = atof(arg[6]), cy = atof(arg[7]), size = atof(arg[8]);
    // T: cloth below this brightness is black. line, low: how much darker than its area a line on white has to be
    // somewhere, and everywhere; wl, wlow: the same on black; skin: times this on skin; len: shortest line; sig:
    // widest. hr, hg, hb: a color (hair) that is black but for lights hl times as bright, near: how close to it. sk:
    // skin has at least this much green for its red; neck: skin with less is in the shade, black, from an area of shade
    // points on. eye: what is darker in the middle of a face (er: how far around) is black. rimw: width of the light on
    // edges facing lx, ly. bm: how blue the background is; hole: a smaller area of it that is enclosed belongs to the
    // figure. pk: size of the pattern.
    float T = 100, line = 24, low = 13, wl = 26, wlow = 14, hr = 0, hg = 0, hb = 0, near_ = .06f, bm = 215, sig = 3.2f,
          sk = .66f, lx = .75f, ly = -.65f, rimw = 4.5f, hl = 1.5f, len_ = 200, skin = .45f, hole = 9000, neck = .72f,
          pk = .85f, shade = 6000, eye = 150, er = 16;
    struct {
        const char *k;
        float *v;
    } o_[] = {{"T", &T},       {"line", &line}, {"low", &low},    {"wl", &wl},       {"wlow", &wlow}, {"hr", &hr},
              {"hg", &hg},     {"hb", &hb},     {"near", &near_}, {"bm", &bm},       {"sig", &sig},   {"sk", &sk},
              {"lx", &lx},     {"ly", &ly},     {"rimw", &rimw},  {"hl", &hl},       {"len", &len_},  {"skin", &skin},
              {"hole", &hole}, {"neck", &neck}, {"pk", &pk},      {"shade", &shade}, {"eye", &eye},   {"er", &er}};
    for (int i = 9; i < n; i++)
        for (unsigned k = 0; k < sizeof o_ / sizeof *o_; k++) {
            size_t l = strlen(o_[k].k);
            if (!strncmp(arg[i], o_[k].k, l) && arg[i][l] == '=') *o_[k].v = atof(arg[i] + l + 1);
        }
    st = malloc(sizeof(int) * A);
    seen = malloc(A);
    uint8_t *in = malloc(w * h * 3);
    FILE *f = fopen(arg[1], "rb");
    if (!f || fread(in, 1, w * h * 3, f) != (size_t)w * h * 3) return 1;
    fclose(f);
    float *L = P();
    uint8_t *m = malloc(A), *skn = malloc(A), *hair = malloc(A), *bad = calloc(A, 1);
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            float X = cx + (x + .5f) * size / W - .5f, Y = cy + (y + .5f) * size / W - .5f, c[3] = {0, 0, 0};
            int i = y * W + x, x0 = floorf(X), y0 = floorf(Y);
            if (X < 1 || Y < 1 || X > w - 3 || Y > h - 3) {
                m[i] = skn[i] = hair[i] = 0;
                continue;
            }
            float fx = X - x0, fy = Y - y0, kx[4], ky[4]; // Catmull-Rom keeps the lines sharp
            for (int t = 0; t < 4; t++)
                for (int q = 0; q < 2; q++) {
                    float d = fabsf(t - 1 - (q ? fy : fx)), v = d < 1   ? 1.5f * d * d * d - 2.5f * d * d + 1
                                                                : d < 2 ? -.5f * d * d * d + 2.5f * d * d - 4 * d + 2
                                                                        : 0;
                    (q ? ky : kx)[t] = v;
                }
            for (int j = 0; j < 4; j++)
                for (int t = 0; t < 4; t++) {
                    const uint8_t *p = in + ((y0 + j - 1) * w + x0 + t - 1) * 3;
                    for (int q = 0; q < 3; q++) c[q] += p[q] * kx[t] * ky[j];
                }
            float r = c[0], g = c[1], b = c[2], s = r + g + b + 1, H = hr + hg + hb + 1;
            L[i] = .35f * r + .5f * g + .15f * b;
            m[i] = !(b > bm && b - r > 38 && b - g > 18);
            bad[i] = m[i] && r > 105 && r - b > 45 && g < neck * r && g > .4f * r; // skin in the shade
            skn[i] = !bad[i] && r > 150 && r - b > 38 && g > sk * r;
            hair[i] = hr > 0 && len(r / s - hr / H, len(g / s - hg / H, b / s - hb / H)) < near_ && !skn[i];
        }
    areas(bad, 1, (int)shade, 0, 0, 0);
    areas(m, 0, hole, 1, 0, 0);
    areas(m, 1, 20000, 0, 0, 0);
    float *M = P(), *lum = P(), *a = P();
    for (int i = 0; i < A; i++) M[i] = m[i], lum[i] = m[i] ? L[i] : 0;
    // soft region classes, so that the lines in a region do not count as another one
    for (int i = 0; i < A; i++) a[i] = m[i] && hair[i];
    float *H = gauss(a, 5);
    for (int i = 0; i < A; i++) a[i] = m[i] && skn[i];
    float *K = gauss(a, 5);
    float *lf = gauss(lum, .9f), *mf = gauss(M, .9f), *mw = gauss(M, sig * 2.2f),
          *lr = gauss(lum, 30), *mr = gauss(M, 30);
    uint8_t *base = calloc(A, 1), *weak = calloc(A, 1), *strong = calloc(A, 1), *o = calloc(A, 1);
    float *B = P();
    for (int i = 0; i < A; i++) {
        if (!m[i]) continue;
        float l = lf[i] / fmaxf(mf[i], .1f), reg = lr[i] / fmaxf(mr[i], .1f);
        int hh = H[i] > .42f && H[i] > K[i];
        base[i] = hh ? l > reg * hl : (skn[i] || K[i] > .55f) ? 1 : l > T;
        B[i] = base[i];
    }
    for (int i = 0; i < A; i++) a[i] = m[i] && (skn[i] || bad[i]);
    float *F = gauss(a, er); // eyes: dark or grey in the middle of a face
    for (int i = 0; i < A; i++)
        if (bad[i] || (m[i] && !skn[i] && F[i] > .42f && lf[i] / fmaxf(mf[i], .1f) < eye)) base[i] = 0;
    areas(base, 1, 260, 0, 0, 0);
    float *Lb[2], *Mb[2]; // each class's own surroundings: an edge between two is no line
    for (int v = 0; v < 2; v++) {
        for (int i = 0; i < A; i++) a[i] = m[i] && base[i] == v;
        Mb[v] = gauss(a, sig * 2.2f);
        for (int i = 0; i < A; i++) a[i] = m[i] && base[i] == v ? L[i] : 0;
        Lb[v] = gauss(a, sig * 2.2f);
    }
    for (int i = 0; i < A; i++) a[i] = base[i];
    float *near1 = gauss(a, 2);
    for (int i = 0; i < A; i++) {
        if (!m[i]) continue;
        int v = base[i], dark = !v;
        if (Mb[v][i] < .3f) continue;
        float l = lf[i] / fmaxf(mf[i], .1f), ar = Lb[v][i] / Mb[v][i],
              sc = dark ? fmaxf(.3f, ar / 70) : (K[i] > .5f ? skin : 1);
        if (bad[i]) continue;
        if (dark && (near1[i] > .02f || mw[i] < .9f)) continue;
        float d = ar - l;
        weak[i] = d > (dark ? wlow : low) * sc;
        strong[i] = d > (dark ? wl : line) * sc;
    }
    areas(weak, 1, (int)len_, 0, strong, 1);
    for (int i = 0; i < A; i++) o[i] = m[i] ? 1 + (base[i] ^ weak[i]) : 0;
    // light on the edge: where the outline faces it
    float *E = gauss(M, rimw), *G = gauss(M, 14);
    uint8_t *ink = malloc(A);
    memcpy(ink, o, A);
    for (int y = 1; y < W - 1; y++)
        for (int x = 1; x < W - 1; x++) {
            int i = y * W + x;
            if (!m[i]) continue;
            float gx = G[i + 1] - G[i - 1], gy = G[i + W] - G[i - W], q = len(gx, gy);
            if (q < 1e-6f) continue;
            gx /= -q;
            gy /= -q;
            float c = gx * lx + gy * ly, lit = smooth(c, .25f, .95f), wdt = rimw * 2 * lit;
            float dist = (E[i] - .5f) * rimw * 2.5f; // ~points inside the edge
            if (E[i] < .62f)
                ink[i] = 1;
            else if (lit > .02f && E[i] < .992f && dist < wdt * .5f + .8f && o[i] == 1 && !K[i])
                ink[i] = 2;
        }
    areas(ink, 2, 60, 1, 0, 1);
    areas(ink, 1, 50, 2, 0, 1);
    uint8_t *out = malloc(N * N);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int c[3] = {0, 0, 0};
            for (int j = 0; j < S; j++)
                for (int i = 0; i < S; i++) c[ink[(y * S + j) * W + x * S + i]]++;
            int fig = c[1] + c[2] >= 2, p = rough(id, (x + .5f) / N, (y + .5f) / N, pk);
            out[y * N + x] = fig ? (c[2] >= c[1] ? 2 : 1) : p;
        }
    f = fopen(arg[4], "wb");
    fwrite(out, 1, N * N, f);
    fclose(f);
    return 0;
}
