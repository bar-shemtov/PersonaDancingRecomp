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
enum { N = 1024 };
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
static float *soften(const float *a, int r) {
    float *o = blur(a, r);
    for (int i = 1; i < 3; i++) o = blur(o, r);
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
        static const float b[][4] = {
            {-.03f, .02f, .50f, -10}, {-.40f, -.28f, .17f, 14}, {.36f, -.32f, .15f, 22}, {.40f, .20f, .13f, -16}, {-.42f, .30f, .12f, 30}};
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

static void specks(uint8_t *o, int least) { // areas of a few points disappear in the one around them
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
        if (e < least && around >= 0)
            for (int j = 0; j < e; j++) o[st[j]] = around;
    }
    free(st);
    free(seen);
}
static float smooth(float v, float lo, float hi) {
    v = fmaxf(0, fminf(1, (v - lo) / (hi - lo)));
    return v * v * (3 - 2 * v);
}
int main(int n, char **arg) {
    int w = atoi(arg[2]), h = atoi(arg[3]), id = atoi(arg[5]);
    float cx = atof(arg[6]), cy = atof(arg[7]), size = atof(arg[8]);
    // r, g, b: how much each color counts for the brightness; T: below it black; line, thick: how strong and wide a dark
    // line has to be; skin: the same for faces and hands; hr, hg, hb: a color (hair, a shirt) that is black but for
    // its lights, hl times as bright as it is around them; bm: how blue the background is; least: smallest shape;
    // hole: a smaller area of the background that is enclosed belongs to the figure.
    float wr = .35f, wg = .5f, wb = .15f, T = 105, line = 9, thick = 3, skin = 13, hr0 = 0, hr1 = 0, hr2 = 0, hl = 1.12f,
          near_color = .06f, bm = 215, least = 90, rim = 5, tilt = 0, hole = 2600;
    struct {
        const char *k;
        float *v;
    } o_[] = {{"r", &wr},     {"g", &wg},     {"b", &wb},   {"T", &T},   {"line", &line}, {"thick", &thick},
              {"skin", &skin}, {"hr", &hr0},  {"hg", &hr1}, {"hb", &hr2}, {"hl", &hl},    {"near", &near_color},
              {"bm", &bm},    {"least", &least}, {"rim", &rim}, {"tilt", &tilt}, {"hole", &hole}};
    for (int i = 9; i < n; i++)
        for (unsigned k = 0; k < sizeof o_ / sizeof *o_; k++) {
            size_t l = strlen(o_[k].k);
            if (!strncmp(arg[i], o_[k].k, l) && arg[i][l] == '=') *o_[k].v = atof(arg[i] + l + 1);
        }
    uint8_t *in = malloc(w * h * 3);
    FILE *f = fopen(arg[1], "rb");
    if (!f || fread(in, 1, w * h * 3, f) != (size_t)w * h * 3) return 1;
    fclose(f);
    float *L = plane(), *F = plane(), *Sk = plane(), *Hr = plane();
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float u = (x + .5f) / N - .5f, v = (y + .5f) / N - .5f, c[3];
            turn(&u, &v, tilt);
            float X = cx + (u + .5f) * size - .5f, Y = cy + (v + .5f) * size - .5f;
            X = fmaxf(0, fminf(w - 1.01f, X));
            Y = fmaxf(0, fminf(h - 1.01f, Y));
            int x0 = X, y0 = Y;
            float e = X - x0, g = Y - y0;
            const uint8_t *p = in + (y0 * w + x0) * 3;
            for (int i = 0; i < 3; i++)
                c[i] = (p[i] * (1 - e) + p[i + 3] * e) * (1 - g) + (p[w * 3 + i] * (1 - e) + p[w * 3 + i + 3] * e) * g;
            float r = c[0], G = c[1], b = c[2], s = r + G + b + 1, S = hr0 + hr1 + hr2 + 1;
            int i = y * N + x;
            L[i] = wr * r + wg * G + wb * b;
            F[i] = !(b > bm && b - r > 38 && b - G > 18);
            Sk[i] = r > 170 && r - b > 45 && r - G < 90 && G > .6f * r;
            Hr[i] = hr0 > 0 && len(r / s - hr0 / S, len(G / s - hr1 / S, b / s - hr2 / S)) < near_color;
        }
    // The figure, with the small holes in it (eyes, a badge as blue as the background)
    float *q = soften(F, 2);
    uint8_t *mask = malloc(N * N);
    for (int i = 0; i < N * N; i++) mask[i] = q[i] > .6f;
    int *st = malloc(sizeof(int) * N * N * 5);
    uint8_t *seen = calloc(N, N);
    for (int pass = 0; pass < 2; pass++) { // holes, then loose spots outside
        memset(seen, 0, N * N);
        for (int i = 0; i < N * N; i++) {
            if (mask[i] != pass || seen[i]) continue;
            int m = 0, e = 0;
            st[e++] = i;
            seen[i] = 1;
            while (m < e) {
                int j = st[m++], x = j % N, v[4] = {x ? j - 1 : -1, x < N - 1 ? j + 1 : -1, j - N, j + N};
                for (int k = 0; k < 4; k++)
                    if (v[k] >= 0 && v[k] < N * N && mask[v[k]] == pass && !seen[v[k]]) seen[v[k]] = 1, st[e++] = v[k];
            }
            if (e < (pass ? 2600 : hole))
                for (int j = 0; j < e; j++) mask[st[j]] = !pass;
        }
    }
    float *M = plane(), *lum = plane();
    for (int i = 0; i < N * N; i++) M[i] = mask[i], lum[i] = mask[i] ? L[i] : 0, Sk[i] *= mask[i], Hr[i] *= mask[i];
    // Averages of the figure alone, so that its edge is no line
    const int t = (int)thick;
    float *fine = soften(lum, 1), *wide = soften(lum, 3 * t), *far_ = soften(lum, 40), *mf = soften(M, 1), *mw = soften(M, 3 * t),
          *mr = soften(M, 40), *sk = soften(Sk, 5), *hr = soften(Hr, 5), *ink = plane();
    for (int i = 0; i < N * N; i++) {
        if (!mask[i]) continue;
        const float l = fine[i] / fmaxf(mf[i], .1f), around = wide[i] / fmaxf(mw[i], .1f), region = far_[i] / fmaxf(mr[i], .1f);
        const float drawn = smooth(around - l, line * .7f, line * 1.3f); // a dark line
        if (hr[i] > .5f && hr[i] > sk[i]) ink[i] = smooth(l, region * hl - 3, region * hl + 3);
        else if (sk[i] > .5f) ink[i] = 1 - smooth(around - l, skin * .7f, skin * 1.3f);
        else ink[i] = smooth(l, T - 6, T + 6) * (1 - drawn);
    }
    float *round_ = soften(ink, 2), *grow = soften(M, (int)rim), *edge = soften(M, 2);
    uint8_t *o = malloc(N * N); // 0 = clear, 1 = black, 2 = white
    for (int i = 0; i < N * N; i++) {
        const int p = pattern(id, (i % N + .5f) / N, (i / N + .5f) / N);
        o[i] = edge[i] > .5f ? (round_[i] > .5f && edge[i] > .93f ? 2 : 1) : grow[i] > .02f ? (p ? 2 : 0) : p;
    }
    specks(o, (int)least);
    f = fopen(arg[4], "wb");
    fwrite(o, 1, N * N, f);
    fclose(f);
    return 0;
}
