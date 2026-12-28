// Check of the VideoOut vblank schedule (libSceVideoOut/ps4_vblank_clock.h).
// Build and run: tests/runtime/vblank_clock_test.py
//
// Deterministic part: tick times are n * 1000/60 ms exactly, the next-tick rule
// advances by one when on time and skips ahead (no catch-up burst) after missed
// ticks. Real-time part: the vblank thread's loop (time-constraint policy,
// mach_wait_until on absolute ticks) over 300 ticks has a mean period within
// 0.1% of 16.6667 ms, no drift between halves, and wake-ups close to the tick;
// a forced 50 ms stall advances the count by the elapsed ticks with one wake-up.
//
// Host pause (core/ps4_host_pause.c, the real file): the pause arithmetic of the header, then
// the vblank thread's loop on the game clock with a 300 ms host pause in the middle: no wake-up
// during the pause, the tick after the pause is the next tick (count +1, nothing skipped or
// replayed), it is one period of game time after the previous one, the game clock and a
// registered client see the pause, and "recently paused" ends after its window.
#include "ps4_vblank_clock.h"
#include "ps4_host_pause.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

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

enum { TICKS = 300 };
static uint64_t g_wake[TICKS + 1], g_tick[TICKS + 1], g_count[TICKS + 1];
static int g_policy_kr;

// Same loop as vblank_thread_func; one forced stall at wake 200.
static void *vblank_loop(void *arg) {
  (void)arg;
  g_policy_kr = ps4_vblank_thread_set_realtime(500000);
  uint64_t tick = ps4_vblank_tick_at_or_after(ps4_vblank_now_ns() + 1);
  uint64_t count = 0;
  for (int i = 0; i <= TICKS; i++) {
    ps4_vblank_wait_until_ns(ps4_vblank_tick_ns(tick));
    g_wake[i] = ps4_vblank_now_ns();
    g_tick[i] = tick;
    if (i == 200) usleep(50000); // the event posting stalls: ticks are missed
    uint64_t next = ps4_vblank_next_tick(tick, ps4_vblank_now_ns());
    count += next - tick;
    g_count[i] = count;
    tick = next;
  }
  return NULL;
}

// Same loop as vblank_thread_func (game clock, host pause).
enum { PAUSE_TICKS = 90 };
static uint64_t g_pwake[PAUSE_TICKS], g_pgame[PAUSE_TICKS], g_ptick[PAUSE_TICKS], g_pcount[PAUSE_TICKS];

static void *paused_vblank_loop(void *arg) {
  (void)arg;
  ps4_vblank_thread_set_realtime(500000);
  uint64_t tick = ps4_vblank_tick_at_or_after(ps4_host_clock_ns() + 1);
  uint64_t count = 0;
  for (int i = 0; i < PAUSE_TICKS; i++) {
    for (;;) {
      const uint64_t pauses = ps4_host_pause_wait();
      ps4_vblank_wait_until_ns(ps4_vblank_tick_ns(tick) + ps4_host_pause_offset_ns());
      if (ps4_host_pause_wait() == pauses) break;
    }
    g_pwake[i] = ps4_vblank_now_ns();
    g_pgame[i] = ps4_host_clock_ns();
    g_ptick[i] = tick;
    uint64_t next = ps4_vblank_next_tick(tick, ps4_host_clock_ns());
    count += next - tick;
    g_pcount[i] = count;
    tick = next;
  }
  return NULL;
}

static int g_client_pauses, g_client_resumes;
static uint64_t g_client_offset;
static int client_pause(void *user) { (void)user; g_client_pauses++; return 0; }
static void client_resume(void *user, uint64_t offset_ns) { (void)user; g_client_resumes++; g_client_offset = offset_ns; }

static void host_pause_checks(double period) {
  // Arithmetic.
  Ps4VblankPause p = {0};
  EXPECT(ps4_vblank_game_ns(&p, 1000) == 1000, "no pause: game time is host time");
  EXPECT(ps4_vblank_pause_begin(&p, 5000) == 1 && ps4_vblank_pause_begin(&p, 6000) == 0, "begin once");
  EXPECT(ps4_vblank_game_ns(&p, 5000) == 5000 && ps4_vblank_game_ns(&p, 9000) == 5000, "frozen while paused");
  EXPECT(ps4_vblank_pause_end(&p, 9000) == 1 && ps4_vblank_pause_end(&p, 9500) == 0, "end once");
  EXPECT(p.paused_total_ns == 4000, "paused time %llu", (unsigned long long)p.paused_total_ns);
  EXPECT(ps4_vblank_game_ns(&p, 9000) == 5000 && ps4_vblank_game_ns(&p, 9100) == 5100, "continues where it stopped");
  EXPECT(ps4_vblank_host_ns(&p, 5100) == 9100, "host time of a game time");
  ps4_vblank_pause_begin(&p, 20000);
  ps4_vblank_pause_end(&p, 21000);
  EXPECT(p.paused_total_ns == 5000 && ps4_vblank_game_ns(&p, 30000) == 25000, "pauses add up");
  // Tick n of a paused schedule: the next tick after a pause is the tick that was due next.
  Ps4VblankPause q = {0};
  uint64_t t42 = ps4_vblank_tick_ns(42);
  ps4_vblank_pause_begin(&q, t42 + 1000);
  ps4_vblank_pause_end(&q, t42 + 1000 + 20000000000ULL); // 20 s away
  uint64_t back = t42 + 1000 + 20000000000ULL;
  EXPECT(ps4_vblank_next_tick(42, ps4_vblank_game_ns(&q, back)) == 43, "20 s pause: next tick is 43, not 1243");
  EXPECT(ps4_vblank_host_ns(&q, ps4_vblank_tick_ns(43)) == ps4_vblank_tick_ns(43) + 20000000000ULL, "re-based tick");

  // Real time, real core/ps4_host_pause.c.
  static const Ps4HostPauseClient client = {"fixture", client_pause, client_resume, NULL};
  ps4_host_pause_register(&client);
  EXPECT(ps4_host_pause_reasons() == 0 && ps4_host_pause_count() == 0 && !ps4_host_pause_recent(1000000000ULL, NULL),
         "running at start");
  pthread_t th;
  pthread_create(&th, NULL, paused_vblank_loop, NULL);
  usleep(500000);
  const uint64_t game_before = ps4_host_clock_ns();
  const uint64_t host_pause = ps4_vblank_now_ns();
  ps4_host_pause_set(PS4_HOST_PAUSE_SCRIPT, 1);
  ps4_host_pause_set(PS4_HOST_PAUSE_SCENE, 1); // a second reason while paused
  const uint64_t game_paused_a = ps4_host_clock_ns();
  usleep(300000);
  const uint64_t game_paused_b = ps4_host_clock_ns();
  EXPECT(g_client_pauses == 1 && g_client_resumes == 0, "client paused once (%d, %d)", g_client_pauses, g_client_resumes);
  ps4_host_pause_set(PS4_HOST_PAUSE_SCRIPT, 0);
  EXPECT(ps4_host_pause_reasons() == PS4_HOST_PAUSE_SCENE && g_client_resumes == 0, "one reason left: still paused");
  ps4_host_pause_set(PS4_HOST_PAUSE_SCENE, 0);
  const uint64_t host_resume = ps4_vblank_now_ns();
  uint64_t ordinal = 0;
  EXPECT(ps4_host_pause_recent(150000000ULL, &ordinal) && ordinal == 1, "recently paused right after the resume");
  EXPECT(g_client_resumes == 1 && g_client_offset == ps4_host_pause_offset_ns(), "client resumed with the offset");
  EXPECT(game_paused_a == game_paused_b, "game clock stood still (%llu, %llu)",
         (unsigned long long)game_paused_a, (unsigned long long)game_paused_b);
  EXPECT_RT(game_paused_a - game_before < 5000000ULL, "game clock ran %.2f ms between the read and the pause",
            (double)(game_paused_a - game_before) / 1e6);
  const double paused_ms = (double)ps4_host_pause_offset_ns() / 1e6;
  EXPECT(paused_ms > 299.0, "paused time %.1f ms", paused_ms);
  EXPECT_RT(paused_ms < 400.0, "paused time %.1f ms (a 300 ms sleep overslept)", paused_ms);
  pthread_join(th, NULL);
  EXPECT(!ps4_host_pause_recent(150000000ULL, NULL), "recently paused ended");
  // A notice looks like a pause to the guest and stops nothing.
  const int stops = g_client_resumes;
  const uint64_t offset = ps4_host_pause_offset_ns();
  ps4_host_pause_notice("test");
  EXPECT(ps4_host_pause_recent(150000000ULL, &ordinal) && ordinal == 2 && ps4_host_pause_count() == 2, "a notice is recent");
  EXPECT(ps4_host_pause_reasons() == 0 && g_client_resumes == stops && ps4_host_pause_offset_ns() == offset,
         "a notice stops nothing");

  // Classify ticks by game time, not by wake time: a tick due just before the pause whose wake-up
  // ran late (scheduler latency on a loaded host) is held until the resume and delivered then. That
  // is correct; only ticks due at or after the frozen game time must not wake during the pause.
  int in_pause = 0, late_across = 0, skipped = 0, first_after = -1;
  double worst_game_step = 0;
  for (int i = 0; i < PAUSE_TICKS; i++) {
    const int during = g_pwake[i] > host_pause + 2000000ULL && g_pwake[i] < host_resume;
    const int due_after = ps4_vblank_tick_ns(g_ptick[i]) >= game_paused_a;
    if (during && due_after) in_pause++;
    else if (during) late_across++;
    if (first_after < 0 && due_after) first_after = i;
    if (i > 0) {
      if (g_ptick[i] != g_ptick[i - 1] + 1 || g_pcount[i] != g_pcount[i - 1] + 1) skipped++;
      double step = fabs((double)(g_pgame[i] - g_pgame[i - 1]) - period);
      if (step > worst_game_step) worst_game_step = step;
    }
  }
  EXPECT(first_after > 0, "no tick after the pause");
  if (first_after > 0) {
    double gap_ms = (double)(g_pwake[first_after] - g_pwake[first_after - 1]) / 1e6;
    double since_pause_ms = (double)(g_pwake[first_after] - host_pause) / 1e6;
    double after_ms = (double)(g_pwake[first_after] - host_resume) / 1e6;
    printf("host pause: %.1f ms; ticks during the pause %d (late pre-pause ticks %d); tick %llu -> %llu across it "
           "(host gap %.1f ms, %.2f ms after the resume); worst game-time step error %.1f us\n", paused_ms, in_pause,
           late_across, (unsigned long long)g_ptick[first_after - 1], (unsigned long long)g_ptick[first_after], gap_ms,
           after_ms, worst_game_step / 1e3);
    EXPECT_RT(after_ms < period / 1e6 + 2.0, "first tick %.2f ms after the resume", after_ms);
    EXPECT(since_pause_ms > 299.0, "the first tick due after the pause woke %.1f ms after it began", since_pause_ms);
    EXPECT_RT(late_across == 0, "%d ticks due before the pause woke late across it", late_across);
  }
  EXPECT(in_pause == 0, "%d vblank wake-ups during the pause", in_pause);
  EXPECT(skipped == 0, "%d ticks skipped or replayed around the pause", skipped);
  EXPECT_RT(worst_game_step < 2e6, "game-time step off by %.1f us", worst_game_step / 1e3);
}

int main(void) {
  const double period = (double)PS4_VBLANK_PERIOD_NUM / (double)PS4_VBLANK_PERIOD_DEN;
  EXPECT(ps4_vblank_tick_ns(60) == 1000000000ULL, "60 ticks = 1 s");
  EXPECT(ps4_vblank_tick_ns(1) == 16666666ULL, "tick 1 = 16.666666 ms");
  EXPECT(ps4_vblank_tick_ns(3) == 50000000ULL, "tick 3 = 50 ms exactly");
  EXPECT(ps4_vblank_tick_ns(3600000000ULL) == 3600000000ULL / 60 * 1000000000ULL, "exact far ticks");
  EXPECT(ps4_vblank_tick_at_or_after(ps4_vblank_tick_ns(42)) == 42, "at a tick");
  EXPECT(ps4_vblank_tick_at_or_after(ps4_vblank_tick_ns(42) + 1) == 43, "just after a tick");
  EXPECT(ps4_vblank_next_tick(42, ps4_vblank_tick_ns(42) + 20000) == 43, "on time: next tick");
  EXPECT(ps4_vblank_next_tick(42, ps4_vblank_tick_ns(43)) == 44, "woken at the next tick: skip it");
  EXPECT(ps4_vblank_next_tick(42, ps4_vblank_tick_ns(47) + 5) == 48, "late: skip ahead, no burst");

  pthread_t th;
  pthread_create(&th, NULL, vblank_loop, NULL);
  pthread_join(th, NULL);
  EXPECT(g_policy_kr == 0, "time-constraint policy: kr %d", g_policy_kr);

  // Cadence over the 200 ticks before the stall.
  double worst_late = 0, sum_late = 0;
  int consecutive = 1;
  for (int i = 0; i < 200; i++) {
    double late = (double)(g_wake[i] - ps4_vblank_tick_ns(g_tick[i]));
    if (late > worst_late) worst_late = late;
    sum_late += late;
    if (i > 0 && g_tick[i] != g_tick[i - 1] + 1) consecutive = 0;
  }
  double mean = (double)(g_wake[199] - g_wake[0]) / 199.0;
  double h1 = (double)(g_wake[100] - g_wake[0]) / 100.0, h2 = (double)(g_wake[199] - g_wake[100]) / 99.0;
  printf("vblank cadence: mean %.4f ms (tick %.4f ms, %+.4f%%), halves %.4f / %.4f ms, wake after tick "
         "mean %.1f us max %.1f us\n", mean / 1e6, period / 1e6, 100 * (mean - period) / period, h1 / 1e6,
         h2 / 1e6, sum_late / 200 / 1e3, worst_late / 1e3);
  EXPECT_RT(consecutive, "ticks were skipped without a stall");
  EXPECT_RT(fabs(mean - period) < 0.001 * period, "mean period off by more than 0.1%%");
  EXPECT_RT(fabs(h1 - h2) < 0.001 * period, "drift between halves");
  EXPECT_RT(worst_late < 2e6, "wake-up more than 2 ms after its tick");

  // The stall at wake 200: one wake-up, the count advanced by every elapsed tick.
  uint64_t skipped = g_tick[201] - g_tick[200];
  uint64_t expect_ticks = (uint64_t)((g_wake[201] - g_wake[200]) / period + 0.5);
  printf("stall: 50 ms -> next wake skipped to +%llu ticks, count +%llu\n", (unsigned long long)skipped,
         (unsigned long long)(g_count[200] - g_count[199]));
  EXPECT_RT(skipped >= 3 && skipped <= 5, "stall skip %llu ticks", (unsigned long long)skipped);
  EXPECT(g_count[200] - g_count[199] == skipped, "count does not cover the missed ticks");
  EXPECT_RT(expect_ticks == skipped, "next wake not on the first future tick (%llu vs %llu)",
         (unsigned long long)expect_ticks, (unsigned long long)skipped);
  EXPECT(g_tick[202] == g_tick[201] + 1, "no catch-up burst after the stall");

  host_pause_checks(period);

  if (g_failures) {
    printf("FAIL vblank clock fixture: %d failure(s)\n", g_failures);
    return 1;
  }
  if (g_rt_skipped) printf("note: %d real-time check(s) skipped (PS4RECOMP_NO_REALTIME=1)\n", g_rt_skipped);
  printf("PASS vblank clock fixture\n");
  return 0;
}
