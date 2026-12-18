// Synthetic check of the libSceAudioOut shims (ps4_audioout.c).
// Build and run: tests/runtime/audioout_test.py
//
// No game data: every stream is generated here. PS4_AUDIO_DEVICE=manual keeps
// the module from opening CoreAudio; this fixture is the consumer and calls
// ps4_audioout_render() itself, either directly or from a thread that runs on
// a 48 kHz absolute schedule like a device. Checks:
//  - guest format conversion (S16/float, mono/stereo/8ch, 8ch _Std order) to
//    host stereo against an independent double-precision downmix,
//  - mixing of several ports and clamping, sceAudioOutSetVolume gains,
//  - sceAudioOutOutputs argument errors and sceAudioOutOpen validation,
//  - blocking cadence: the producer is paced by the consumer, the queue stays
//    bounded, and the consumed stream equals the produced one (no dropped,
//    duplicated or reordered buffers),
//  - underrun accounting and the bounded stall when no consumer runs,
//  - host pause (core/ps4_host_pause.c, the real file): the consumer takes nothing while
//    paused, the producer blocks far longer than the stall bound without dropping, and the
//    stream continues with the next sample after the resume.
#include "recomp_runtime.h"
#include "ps4_audioout.h"
#include "ps4_host_pause.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;

enum {
  MEM_SIZE = 1 << 22,
  STACK_TOP = 0x3F0000,
  G_PCM = 0x10000,      // up to 2048 frames * 32 bytes
  G_PCM2 = 0x30000,
  G_PARAMS = 0x50000,
  G_VOL = 0x51000,
  RATE = 48000,
};

#define ERR_NOT_OPENED ((int32_t)0x80260001)
#define ERR_INVALID_PORT ((int32_t)0x80260003)
#define ERR_INVALID_POINTER ((int32_t)0x80260004)
#define ERR_PORT_FULL ((int32_t)0x80260005)
#define ERR_INVALID_SIZE ((int32_t)0x80260006)
#define ERR_INVALID_FORMAT ((int32_t)0x80260007)
#define ERR_INVALID_FREQ ((int32_t)0x80260008)

static uint8_t *g_mem;
static int g_failures;

#define EXPECT(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } } while (0)
// Real-time deadline checks (scheduling latency, pacing). A shared virtual machine such as a CI runner cannot
// hold them: with PS4RECOMP_NO_REALTIME=1 a miss is reported as SKIP instead of a failure (docs/dev/testing.md).
static int g_rt_skipped;
static int no_realtime(void) {
  const char *value = getenv("PS4RECOMP_NO_REALTIME");
  return value && value[0] == '1' && value[1] == 0;
}
#define EXPECT_RT(cond, ...) do { if (!(cond)) { int skip_ = no_realtime(); printf("%s %s:%d: ", skip_ ? "SKIP real-time" : "FAIL", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); if (skip_) g_rt_skipped++; else g_failures++; } } while (0)

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void ctx_init(GuestContext *ctx) {
  memset(ctx, 0, sizeof(*ctx));
  ctx->mem_base = g_mem;
  ctx->mem_size = MEM_SIZE;
}

typedef void (*shim_t)(GuestContext *);
static int64_t call(GuestContext *ctx, shim_t fn, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e,
                    uint64_t f) {
  ctx->rdi = a; ctx->rsi = b; ctx->rdx = c; ctx->rcx = d; ctx->r8 = e; ctx->r9 = f;
  ctx->rsp = STACK_TOP;
  fn(ctx);
  EXPECT(ctx->rsp == STACK_TOP + 8, "shim did not pop the return slot");
  return (int64_t)(int32_t)ctx->rax;
}

static int32_t open_port(GuestContext *ctx, uint32_t type, uint32_t len, uint32_t freq, uint32_t format) {
  return (int32_t)call(ctx, shim_sceAudioOutOpen, 255, type, 0, len, freq, format);
}

static uint32_t fmt_channels(uint32_t f) {
  static const uint32_t ch[8] = {1, 2, 8, 1, 2, 8, 8, 8};
  return ch[f];
}
static int fmt_float(uint32_t f) { return (f >= 3 && f <= 5) || f == 7; }

// Deterministic guest sample for frame i, channel c, in [-0.9, 0.9].
static double sample_value(uint32_t i, uint32_t c) {
  return 0.9 * sin(0.013 * (double)(i + 1) * (double)(c + 1) + 0.5 * (double)c);
}

static void write_guest(uint64_t addr, uint32_t format, uint32_t frames, uint32_t offset) {
  uint32_t ch = fmt_channels(format);
  for (uint32_t i = 0; i < frames; i++) {
    for (uint32_t c = 0; c < ch; c++) {
      double v = sample_value(i + offset, c);
      if (fmt_float(format)) {
        float x = (float)v;
        memcpy(g_mem + addr + ((size_t)i * ch + c) * 4, &x, 4);
      } else {
        int16_t x = (int16_t)lrint(v * 32767.0);
        memcpy(g_mem + addr + ((size_t)i * ch + c) * 2, &x, 2);
      }
    }
  }
}

// Independent expectation: named speaker positions, ITU-style -3 dB downmix.
static void expected_stereo(uint32_t format, uint32_t i, double *l, double *r) {
  uint32_t ch = fmt_channels(format);
  double v[8];
  for (uint32_t c = 0; c < ch; c++) {
    double x = sample_value(i, c);
    v[c] = fmt_float(format) ? (double)(float)x : (double)(int16_t)lrint(x * 32767.0) / 32768.0;
  }
  if (ch == 1) { *l = *r = v[0]; return; }
  if (ch == 2) { *l = v[0]; *r = v[1]; return; }
  double fl = v[0], fr = v[1], cen = v[2], sl, sr, bl, br;
  if (format == 6 || format == 7) { bl = v[4]; br = v[5]; sl = v[6]; sr = v[7]; }
  else { sl = v[4]; sr = v[5]; bl = v[6]; br = v[7]; }
  double k = sqrt(0.5);
  *l = fl + k * (cen + sl + bl);
  *r = fr + k * (cen + sr + br);
  if (*l > 1) *l = 1;
  if (*l < -1) *l = -1;
  if (*r > 1) *r = 1;
  if (*r < -1) *r = -1;
}

static void test_open_validation(GuestContext *ctx) {
  EXPECT(open_port(ctx, 0, 256, RATE, 8) == ERR_INVALID_FORMAT, "format 8 accepted");
  EXPECT(open_port(ctx, 0, 100, RATE, 5) == ERR_INVALID_SIZE, "length 100 accepted");
  EXPECT(open_port(ctx, 0, 0, RATE, 5) == ERR_INVALID_SIZE, "length 0 accepted");
  EXPECT(open_port(ctx, 0, 256, 44100, 5) == ERR_INVALID_FREQ, "44.1 kHz accepted");
}

static void test_formats(GuestContext *ctx) {
  static float out[2048 * 2];
  for (uint32_t format = 0; format < 8; format++) {
    int32_t h = open_port(ctx, 0, 256, RATE, format);
    EXPECT(h > 0, "open format %u -> %d", format, h);
    if (h <= 0) continue;
    double worst = 0;
    for (uint32_t block = 0; block < 3; block++) {
      write_guest(G_PCM, format, 256, block * 256);
      EXPECT(call(ctx, shim_sceAudioOutOutput, (uint64_t)h, G_PCM, 0, 0, 0, 0) == 0, "output format %u", format);
    }
    ps4_audioout_render(out, 768);
    for (uint32_t i = 0; i < 768; i++) {
      double l, r;
      expected_stereo(format, i, &l, &r);
      double e = fmax(fabs(out[2 * i] - l), fabs(out[2 * i + 1] - r));
      if (e > worst) worst = e;
    }
    EXPECT(worst < 2e-6, "format %u max error %g", format, worst);
    EXPECT(ps4_audioout_port_underrun_frames(h) == 0, "format %u underrun", format);
    EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)h, 0, 0, 0, 0, 0) == 0, "close");
    printf("format %u: %u ch %s, max |error| %.3g\n", format, fmt_channels(format),
           fmt_float(format) ? "float" : "s16", worst);
  }
}

static void put_stereo_const(uint64_t addr, uint32_t frames, float l, float r) {
  for (uint32_t i = 0; i < frames; i++) {
    memcpy(g_mem + addr + (size_t)i * 8, &l, 4);
    memcpy(g_mem + addr + (size_t)i * 8 + 4, &r, 4);
  }
}

static void test_mix_volume_outputs(GuestContext *ctx) {
  static float out[512 * 2];
  int32_t a = open_port(ctx, 0, 256, RATE, 4);
  int32_t b = open_port(ctx, 1, 256, RATE, 4);
  int32_t c = open_port(ctx, 0, 512, RATE, 4);
  EXPECT(a > 0 && b > 0 && c > 0 && a != b && b != c, "open %d %d %d", a, b, c);

  // Outputs argument errors.
  int32_t *p = (int32_t *)(g_mem + G_PARAMS);
  uint64_t *pp = (uint64_t *)(g_mem + G_PARAMS);
  p[0] = a; p[1] = 0; pp[1] = G_PCM; p[4] = a; p[5] = 0; pp[3] = G_PCM2;
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == ERR_INVALID_PORT, "duplicate handle");
  p[4] = c;
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == ERR_INVALID_SIZE, "length mismatch");
  p[4] = 15;
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == ERR_NOT_OPENED, "unopened port");
  EXPECT(call(ctx, shim_sceAudioOutOutputs, 0, 2, 0, 0, 0, 0) == ERR_INVALID_POINTER, "null params");
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 0, 0, 0, 0, 0) == ERR_PORT_FULL, "num 0");
  p[4] = b; pp[3] = MEM_SIZE - 16;
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == ERR_INVALID_POINTER, "pcm past memory");
  EXPECT(call(ctx, shim_sceAudioOutOutput, 15, G_PCM, 0, 0, 0, 0) == ERR_NOT_OPENED, "output unopened");
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)c, 0, 0, 0, 0, 0) == 0, "close c");
  ps4_audioout_render(out, 512);
  EXPECT(ps4_audioout_port_underrun_frames(a) == 0, "rejected calls queued data");

  // Two ports summed, then clamped; one channel at -6 dB.
  put_stereo_const(G_PCM, 256, 0.25f, -0.5f);
  put_stereo_const(G_PCM2, 256, 0.25f, -0.75f);
  pp[3] = G_PCM2;
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == 256, "outputs returns frames");
  int32_t *vol = (int32_t *)(g_mem + G_VOL);
  for (int i = 0; i < 8; i++) vol[i] = 0x7fffffff; // must be ignored: flag selects channel 0 only
  vol[0] = 16384;
  EXPECT(call(ctx, shim_sceAudioOutSetVolume, (uint64_t)b, 1, G_VOL, 0, 0, 0) == 0, "set volume");
  EXPECT(call(ctx, shim_sceAudioOutSetVolume, (uint64_t)b, 1, 0, 0, 0, 0) == ERR_INVALID_POINTER, "null vol");
  EXPECT(call(ctx, shim_sceAudioOutOutputs, G_PARAMS, 2, 0, 0, 0, 0) == 256, "outputs 2");
  ps4_audioout_render(out, 512);
  EXPECT(out[0] == 0.5f && out[1] == -1.0f, "mix block 1: %g %g", out[0], out[1]);
  EXPECT(out[2 * 300] == 0.375f && out[2 * 300 + 1] == -1.0f, "mix block 2 (volume): %g %g", out[600], out[601]);

  // Underrun accounting: the consumer asks for more than is queued.
  EXPECT(call(ctx, shim_sceAudioOutOutput, (uint64_t)a, G_PCM, 0, 0, 0, 0) == 0, "output a");
  uint64_t before = ps4_audioout_port_underrun_frames(a);
  ps4_audioout_render(out, 512);
  EXPECT(out[2 * 255] == 0.25f && out[2 * 256] == 0.0f && out[2 * 511 + 1] == 0.0f, "short block not silent");
  EXPECT(ps4_audioout_port_underrun_frames(a) - before == 256, "underrun frames %llu",
         (unsigned long long)(ps4_audioout_port_underrun_frames(a) - before));
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)a, 0, 0, 0, 0, 0) == 0, "close a");
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)b, 0, 0, 0, 0, 0) == 0, "close b");
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)b, 0, 0, 0, 0, 0) == ERR_NOT_OPENED, "double close");
  EXPECT(call(ctx, shim_sceAudioOutOutput, (uint64_t)a, G_PCM, 0, 0, 0, 0) == ERR_NOT_OPENED, "output closed");
}

// ---- Real-time cadence ----
enum { DEV_PERIOD = 512, CAD_BUFFERS = 600, CAD_FRAMES = CAD_BUFFERS * 256 };
static volatile int g_consumer_run;
static float *g_consumed;      // left channel of every rendered frame
static uint64_t g_consumed_n;
static uint64_t g_consumed_cap;

static void *consumer_thread(void *arg) {
  (void)arg;
  static float buf[DEV_PERIOD * 2];
  double start = now_s();
  for (uint64_t n = 1; g_consumer_run; n++) {
    double due = start + (double)n * DEV_PERIOD / RATE;
    double wait = due - now_s();
    if (wait > 0) usleep((useconds_t)(wait * 1e6));
    ps4_audioout_render(buf, DEV_PERIOD);
    for (uint32_t i = 0; i < DEV_PERIOD && g_consumed_n < g_consumed_cap; i++) g_consumed[g_consumed_n++] = buf[2 * i];
  }
  return NULL;
}

static void test_cadence(GuestContext *ctx) {
  int32_t h = open_port(ctx, 0, 256, RATE, 5); // Float_8CH like P3D
  EXPECT(h > 0, "open cadence port");
  g_consumed_cap = CAD_FRAMES * 2;
  g_consumed = calloc(g_consumed_cap, sizeof(float));
  g_consumed_n = 0;
  g_consumer_run = 1;
  pthread_t th;
  pthread_create(&th, NULL, consumer_thread, NULL);
  // FL carries a sample counter (exact in float), every other channel zero.
  double t0 = now_s(), t_burst = 0;
  int immediate = 0;
  for (uint32_t k = 0; k < CAD_BUFFERS; k++) {
    float *dst = (float *)(g_mem + G_PCM);
    memset(dst, 0, 256 * 32);
    for (uint32_t i = 0; i < 256; i++) dst[i * 8] = (float)(k * 256 + i + 1) / 262144.0f;
    double c0 = now_s();
    int32_t rc = (int32_t)call(ctx, shim_sceAudioOutOutput, (uint64_t)h, G_PCM, 0, 0, 0, 0);
    double dt = now_s() - c0;
    EXPECT(rc == 0, "cadence output %u rc %d", k, rc);
    if (k < 8 && dt < 0.001) immediate++;
    if (k == 7) t_burst = now_s();
  }
  double elapsed = now_s() - t0;
  // Underruns while the producer was running (the queue still holds data here).
  uint64_t underrun = ps4_audioout_port_underrun_frames(h);
  // Let the consumer drain what is queued, then stop it.
  usleep(100000);
  g_consumer_run = 0;
  pthread_join(th, NULL);
  double paced = (now_s() - t_burst) > 0 ? elapsed - (t_burst - t0) : 0;
  double expected = (double)(CAD_BUFFERS - 8) * 256 / RATE;
  printf("cadence: %d of the first 8 calls returned at once; %u buffers in %.3f s, paced part %.3f s "
         "(device time %.3f s)\n", immediate, CAD_BUFFERS, elapsed, paced, expected);
  EXPECT(immediate >= 3, "producer was not allowed a startup burst (%d)", immediate);
  EXPECT_RT(fabs(paced - expected) < 0.06 * expected, "producer not paced by the consumer: %.3f vs %.3f", paced, expected);

  // The consumed FL stream must be exactly 1..N after leading silence.
  uint64_t first = 0;
  while (first < g_consumed_n && g_consumed[first] == 0.0f) first++;
  uint64_t mismatches = 0, gaps = 0;
  uint32_t expect_idx = 1;
  for (uint64_t i = first; i < g_consumed_n && expect_idx <= CAD_FRAMES; i++) {
    float want = (float)expect_idx / 262144.0f;
    if (g_consumed[i] == want) {
      expect_idx++;
    } else if (g_consumed[i] == 0.0f) {
      gaps++; // underrun silence: allowed only if counted below
    } else {
      mismatches++;
      expect_idx++;
    }
  }
  printf("cadence: consumed %u of %u produced frames in order, %llu wrong, %llu silent gap frames, "
         "underrun frames while producing %llu\n", expect_idx - 1, CAD_FRAMES, (unsigned long long)mismatches,
         (unsigned long long)gaps, (unsigned long long)underrun);
  EXPECT(expect_idx - 1 == CAD_FRAMES, "not every produced frame was consumed (%u)", expect_idx - 1);
  EXPECT(mismatches == 0, "dropped, duplicated or reordered frames: %llu", (unsigned long long)mismatches);
  EXPECT(gaps <= underrun, "silent gaps %llu exceed counted underruns %llu", (unsigned long long)gaps,
         (unsigned long long)underrun);
  EXPECT(ps4_audioout_port_underrun_frames(h) > underrun, "drained queue not counted as underrun");
  EXPECT_RT(underrun < CAD_FRAMES / 100, "underruns with a real-time consumer: %llu frames", (unsigned long long)underrun);
  free(g_consumed);

  // No consumer: the queue fills, then the call returns after the stall bound
  // instead of blocking the guest output thread forever.
  int blocked_ok = 0;
  double s0 = now_s();
  for (int k = 0; k < 16; k++) {
    double c0 = now_s();
    call(ctx, shim_sceAudioOutOutput, (uint64_t)h, G_PCM, 0, 0, 0, 0);
    double dt = now_s() - c0;
    if (dt > 0.2 && dt < 0.6) { blocked_ok = 1; break; }
  }
  printf("stall: output returned after %.3f s without a consumer\n", now_s() - s0);
  EXPECT(blocked_ok, "no bounded stall when the consumer stopped");
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)h, 0, 0, 0, 0, 0) == 0, "close cadence port");
}

// Host pause. The producer writes HP_BUFFERS buffers whose FL channel counts frames.
enum { HP_BUFFERS = 40, HP_FRAMES = HP_BUFFERS * 256 };
static int32_t g_hp_port;
static _Atomic int g_hp_done;
static _Atomic int g_hp_bad_rc;

static void *hp_producer(void *arg) {
  (void)arg;
  GuestContext ctx;
  ctx_init(&ctx);
  for (uint32_t k = 0; k < HP_BUFFERS; k++) {
    float *dst = (float *)(g_mem + G_PCM2);
    memset(dst, 0, 256 * 32);
    for (uint32_t i = 0; i < 256; i++) dst[i * 8] = (float)(k * 256 + i + 1) / 262144.0f;
    if (call(&ctx, shim_sceAudioOutOutput, (uint64_t)g_hp_port, G_PCM2, 0, 0, 0, 0) != 0) g_hp_bad_rc++;
    g_hp_done++;
  }
  return NULL;
}

static void test_host_pause(GuestContext *ctx) {
  g_hp_port = open_port(ctx, 0, 256, RATE, 5);
  EXPECT(g_hp_port > 0, "open pause port");
  static float out[HP_FRAMES + 4096], buf[256 * 2];
  uint32_t got = 0;
  pthread_t th;
  pthread_create(&th, NULL, hp_producer, NULL);
  // Consume 2048 frames, then pause.
  double t0 = now_s();
  while (got < 2048 && now_s() - t0 < 5.0) {
    ps4_audioout_render(buf, 256);
    for (uint32_t i = 0; i < 256; i++) if (buf[2 * i] != 0.0f) out[got++] = buf[2 * i];
    usleep(2000);
  }
  ps4_host_pause_set(PS4_HOST_PAUSE_SCRIPT, 1);
  usleep(50000); // the producer fills the queue and blocks
  const int done_a = g_hp_done;
  int nonzero = 0;
  for (int n = 0; n < 40; n++) { // 0.8 s: more than three stall bounds
    ps4_audioout_render(buf, 256);
    for (uint32_t i = 0; i < 512; i++) nonzero += buf[i] != 0.0f;
    usleep(20000);
  }
  const int done_b = g_hp_done;
  printf("host pause: %u frames consumed before; producer at %d then %d of %d buffers during 0.8 s paused; "
         "%d non-silent samples rendered while paused\n", got, done_a, done_b, HP_BUFFERS, nonzero);
  EXPECT(nonzero == 0, "the consumer rendered audio while paused");
  EXPECT(done_a == done_b && done_b < HP_BUFFERS, "the producer was not blocked while paused (%d -> %d)", done_a, done_b);
  ps4_host_pause_set(PS4_HOST_PAUSE_SCRIPT, 0);
  t0 = now_s();
  while (got < HP_FRAMES && now_s() - t0 < 5.0) {
    ps4_audioout_render(buf, 256);
    for (uint32_t i = 0; i < 256; i++) if (buf[2 * i] != 0.0f && got < HP_FRAMES + 4096) out[got++] = buf[2 * i];
    usleep(2000);
  }
  pthread_join(th, NULL);
  uint32_t wrong = 0;
  for (uint32_t i = 0; i < got && i < HP_FRAMES; i++) wrong += out[i] != (float)(i + 1) / 262144.0f;
  printf("host pause: %u of %u frames consumed in order across the pause, %u wrong, %d output errors\n",
         got - wrong, HP_FRAMES, wrong, (int)g_hp_bad_rc);
  EXPECT(got == HP_FRAMES && wrong == 0, "stream not continuous across the pause (%u frames, %u wrong)", got, wrong);
  EXPECT(g_hp_bad_rc == 0 && g_hp_done == HP_BUFFERS, "producer result");
  EXPECT(call(ctx, shim_sceAudioOutClose, (uint64_t)g_hp_port, 0, 0, 0, 0, 0) == 0, "close pause port");
}

int main(void) {
  setenv("PS4_AUDIO_DEVICE", "manual", 1);
  unsetenv("PS4_AUDIO_CAPTURE_DIR");
  unsetenv("PS4_AUDIO_TRACE");
  g_mem = calloc(1, MEM_SIZE);
  GuestContext *ctx = calloc(1, sizeof(GuestContext));
  ctx_init(ctx);
  test_open_validation(ctx);
  test_formats(ctx);
  test_mix_volume_outputs(ctx);
  test_cadence(ctx);
  test_host_pause(ctx);
  if (g_failures) {
    printf("FAIL audioout fixture: %d failure(s)\n", g_failures);
    return 1;
  }
  if (g_rt_skipped) printf("note: %d real-time check(s) skipped (PS4RECOMP_NO_REALTIME=1)\n", g_rt_skipped);
  printf("PASS audioout fixture\n");
  return 0;
}
