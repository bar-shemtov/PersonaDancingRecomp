// A picture of a dancer's 3D model on COLLECTION's plain blue background -> a black and white portrait with a
// pattern behind it, in the style of those in Persona 5's main menu. Used by tools/dev/portraits.py.
//
//   portrait_ink RGB WIDTH HEIGHT OUT DANCER X Y SIZE [name=value...]
//
// RGB is raw 24-bit; X, Y and SIZE are the part of it to use. OUT gets 1024 x 1024 bytes: 0 clear, 1 black, 2 white.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { S = 2048, N = 1024 };
static float *plane(void) { return calloc(N * N, sizeof(float)); }
static float *blur(const float *a, int r) {
    double *s = calloc((N + 1) * (N + 1), sizeof *s);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            s[(y + 1) * (N + 1) + x + 1] =
                a[y * N + x] + s[y * (N + 1) + x + 1] + s[(y + 1) * (N + 1) + x] - s[y * (N + 1) + x];
    float *o = plane();
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int x0 = x - r < 0 ? 0 : x - r, y0 = y - r < 0 ? 0 : y - r, x1 = x + r + 1 > N ? N : x + r + 1,
                y1 = y + r + 1 > N ? N : y + r + 1;
            o[y * N + x] =
                (float)((s[y1 * (N + 1) + x1] - s[y0 * (N + 1) + x1] - s[y1 * (N + 1) + x0] + s[y0 * (N + 1) + x0]) /
                        ((x1 - x0) * (y1 - y0)));
        }
    free(s);
    return o;
}
static int g_passes = 2;
static float *soften(const float *a, int r) {
    float *o = blur(a, r);
    for (int i = 1; i < g_passes; i++) o = blur(o, r);
    return o;
}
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
        t = fmodf(atan2f(x, -y) * 180 / PI + 360, 360);
        int i = (int)(t / 15);
        float q = fabsf(t - 15 * i - 7.5f) / 7.5f;
        float r = .40f + .16f * hash(i + 40);
        return d > .12f && d < r * (1.12f - q * .45f) && q < .62f * (.35f + d / .5f);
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

static uint8_t *mark(const uint8_t *in, uint8_t want) { // what is connected to the edge
    uint8_t *o = calloc(N, N);
    int *st = malloc(sizeof(int) * N * N * 5), n = 0;
    for (int x = 0; x < N; x++) {
        st[n++] = x;
        st[n++] = x * N;
        st[n++] = x * N + N - 1;
        st[n++] = N * N - N + x;
    }
    while (n) {
        int i = st[--n];
        if (o[i] || in[i] != want) continue;
        o[i] = 1;
        int x = i % N;
        if (x) st[n++] = i - 1;
        if (x < N - 1) st[n++] = i + 1;
        if (i >= N) st[n++] = i - N;
        if (i < N * N - N) st[n++] = i + N;
    }
    free(st);
    return o;
}
static void specks(uint8_t *o) { // areas of a few points disappear in the one around them
    int *st = malloc(sizeof(int) * N * N);
    uint8_t *seen = calloc(N, N);
    for (int i = 0; i < N * N; i++) {
        if (seen[i]) continue;
        int m = 0, e = 0, around = -1;
        st[e++] = i;
        seen[i] = 1;
        while (m < e) {
            int j = st[m++], x = j % N, v[4] = {x ? j - 1 : -1, x < N - 1 ? j + 1 : -1, j - N, j + N};
            for (int k = 0; k < 4; k++) {
                if (v[k] < 0 || v[k] >= N * N) continue;
                if (o[v[k]] != o[i])
                    around = o[v[k]];
                else if (!seen[v[k]])
                    seen[v[k]] = 1, st[e++] = v[k];
            }
        }
        if (e < 14 && around >= 0)
            for (int j = 0; j < e; j++) o[st[j]] = around;
    }
    free(st);
    free(seen);
}
int main(int n, char **arg) {
    int w = atoi(arg[2]), h = atoi(arg[3]), id = atoi(arg[5]);
    float cx = atof(arg[6]), cy = atof(arg[7]), size = atof(arg[8]);
    float hl = 4, fd = 7, T = 118, hr0 = 0, hr1 = 0, hr2 = 0, light = 0, passes = 2, dk = 16, lt = 11, lo = 40,
          skinlo = 92, tilt = 0, bm = 195;
    struct {
        const char *k;
        float *v;
    } o_[] = {{"hl", &hl},  {"fd", &fd},         {"T", &T},           {"hr", &hr0}, {"hg", &hr1},
              {"hb", &hr2}, {"light", &light},   {"passes", &passes}, {"dk", &dk},  {"lt", &lt},
              {"lo", &lo},  {"skinlo", &skinlo}, {"tilt", &tilt},     {"bm", &bm}};
    for (int i = 9; i < n; i++)
        for (unsigned k = 0; k < sizeof o_ / sizeof *o_; k++) {
            size_t l = strlen(o_[k].k);
            if (!strncmp(arg[i], o_[k].k, l) && arg[i][l] == '=') *o_[k].v = atof(arg[i] + l + 1);
        }
    g_passes = (int)passes;
    uint8_t *in = malloc(w * h * 3);
    FILE *f = fopen(arg[1], "rb");
    if (!f || fread(in, 1, w * h * 3, f) != (size_t)w * h * 3) return 1;
    fclose(f);
    float *L = plane(), *F = plane(), *Sk = plane(), *Hr = plane();
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float u = (x + .5f) / N - .5f, v = (y + .5f) / N - .5f;
            turn(&u, &v, tilt);
            float X = cx + (u + .5f) * size - .5f, Y = cy + (v + .5f) * size - .5f, c[3] = {0};
            X = fmaxf(0, fminf(w - 1.01f, X));
            Y = fmaxf(0, fminf(h - 1.01f, Y));
            int x0 = X, y0 = Y;
            float e = X - x0, g = Y - y0;
            const uint8_t *p = in + (y0 * w + x0) * 3;
            for (int i = 0; i < 3; i++)
                c[i] = (p[i] * (1 - e) + p[i + 3] * e) * (1 - g) + (p[w * 3 + i] * (1 - e) + p[w * 3 + i + 3] * e) * g;
            float r = c[0], G = c[1], b = c[2];
            int i = y * N + x;
            L[i] = .35f * r + .5f * G + .15f * b;
            F[i] = !(b > bm && b - r > 75 && b - G > 60);
            Sk[i] = r > 120 && r - b > 30 && G > .55f * r;
            float s = r + G + b + 1, S = hr0 + hr1 + hr2 + 1;
            Hr[i] = hr0 > 0 && len(r / s - hr0 / S, len(G / s - hr1 / S, b / s - hr2 / S)) < .055f && s < S * 1.9f;
        }
    float *q = soften(F, 3);
    uint8_t *mask = malloc(N * N), *ho = malloc(N * N);
    for (int i = 0; i < N * N; i++) mask[i] = q[i] > .84f;
    uint8_t *out = mark(mask, 0);
    for (int i = 0; i < N * N; i++) {
        ho[i] = !mask[i] && !out[i];
    }
    int *st = malloc(sizeof(int) * N * N * 5);
    uint8_t *seen = calloc(N, N); // small holes belong to the figure, large ones are gaps
    for (int i = 0; i < N * N; i++) {
        if (!ho[i] || seen[i]) continue;
        int m = 0, e = 0;
        st[e++] = i;
        seen[i] = 1;
        while (m < e) {
            int j = st[m++], v[4] = {j - 1, j + 1, j - N, j + N};
            for (int k = 0; k < 4; k++)
                if (v[k] >= 0 && v[k] < N * N && ho[v[k]] && !seen[v[k]]) {
                    seen[v[k]] = 1;
                    st[e++] = v[k];
                }
        }
        for (int j = 0; j < e; j++) {
            if (e < 1500)
                mask[st[j]] = 1;
            else
                ho[st[j]] = 0;
        }
    }
    float *lum = plane(), *M = plane();
    for (int i = 0; i < N * N; i++) {
        lum[i] = mask[i] ? L[i] : light ? light : 25;
        M[i] = mask[i];
        Sk[i] *= mask[i];
        Hr[i] *= mask[i];
    }
    float *near_ = soften(lum, 14), *fine = soften(lum, 2), *small = soften(lum, 9), *sharp = soften(lum, 1);
    float *sk = soften(Sk, 8), *hr = soften(Hr, 8), *ink = plane();
    for (int i = 0; i < N * N; i++) {
        if (!mask[i]) continue;
        float l = fine[i], m = near_[i];
        if (hr[i] > .6f && hr[i] > sk[i])
            ink[i] = hl < 0 ? l > m + hl : l > m + hl;
        else if (sk[i] > .25f)
            ink[i] = !(sharp[i] < small[i] - fd || sharp[i] < skinlo);
        else if (m > T - 14 && l > T - 30)
            ink[i] = !(l < m - dk);
        else
            ink[i] = l > T || (l > m + lt && l > lo);
    }
    float *grow = soften(M, 4), *soft = soften(ink, 4);
    uint8_t *o = malloc(N * N); // 0 = clear, 1 = black, 2 = white
    for (int i = 0; i < N * N; i++) {
        int p = pattern(id, (i % N + .5f) / N, (i / N + .5f) / N);
        if (mask[i])
            o[i] = !ho[i] && ink[i] ? 2 : 1;
        else if (grow[i] > .16f)
            o[i] = p ? 2 : soft[i] > .5f * grow[i] && grow[i] > .3f ? 1 : 0;
        else
            o[i] = p;
    }
    specks(o);
    f = fopen(arg[4], "wb");
    fwrite(o, 1, N * N, f);
    fclose(f);
    return 0;
}
