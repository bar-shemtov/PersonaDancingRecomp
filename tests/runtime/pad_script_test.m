// Synthetic check for PS4_PAD_SCRIPT parsing and timing (ps4_pad.m).
// Build and run: tests/runtime/pad_script_test.py
// The pad module is included directly; gettimeofday is faked so the
// process-uptime clock is controlled by this test.
#include <sys/time.h>
#include <sys/proc_info.h>
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static uint64_t g_fake_ms = 0;
static double g_fake_base_us = 0.0;

static int pad_test_gettimeofday(struct timeval *tv, void *tz) {
  (void)tz;
  const double us = g_fake_base_us + (double)g_fake_ms * 1000.0;
  tv->tv_sec = (time_t)(us / 1e6);
  tv->tv_usec = (suseconds_t)(us - (double)tv->tv_sec * 1e6);
  return 0;
}

#define gettimeofday pad_test_gettimeofday
#include "../../local/ps4recomp-full/pkg/runtime/modules/libScePad/ps4_pad.m"
#undef gettimeofday

static int g_failures = 0;

static void expect_buttons(uint64_t ms, uint32_t want, const char *label) {
  g_fake_ms = ms;
  const uint32_t got = pad_script_buttons();
  if (got != want) {
    fprintf(stderr, "FAIL %s at %llu ms: got 0x%x want 0x%x\n", label, (unsigned long long)ms, got, want);
    g_failures++;
  }
}

int main(void) {
  struct proc_bsdinfo info;
  if (proc_pidinfo(getpid(), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != (int)sizeof(info)) {
    fprintf(stderr, "FAIL proc_pidinfo\n");
    return 1;
  }
  g_fake_base_us = (double)info.pbi_start_tvsec * 1e6 + (double)info.pbi_start_tvusec;
  // The runner sets PS4_PAD_SCRIPT to
  // "cross@100+50,circle@1000+100/1000*3,square@500+10/200,l3@100000+20,r3@100000+20".
  expect_buttons(0, 0, "before any step");
  expect_buttons(100, ORBIS_PAD_BUTTON_CROSS, "one-shot start");
  expect_buttons(149, ORBIS_PAD_BUTTON_CROSS, "one-shot end-1");
  expect_buttons(150, 0, "one-shot end");
  expect_buttons(999, 0, "repeat before start");
  expect_buttons(1000, ORBIS_PAD_BUTTON_CIRCLE, "repeat press 1");
  expect_buttons(1099, ORBIS_PAD_BUTTON_CIRCLE, "repeat press 1 end-1");
  expect_buttons(1100, ORBIS_PAD_BUTTON_SQUARE, "repeat gap (square still pressing)");
  expect_buttons(1150, 0, "repeat gap, no other step");
  expect_buttons(2050, ORBIS_PAD_BUTTON_CIRCLE, "repeat press 2");
  expect_buttons(3000, ORBIS_PAD_BUTTON_CIRCLE, "repeat press 3");
  expect_buttons(4000, 0, "repeat count reached (no 4th press)");
  expect_buttons(4050, 0, "repeat count stays off");
  expect_buttons(500, ORBIS_PAD_BUTTON_SQUARE, "unbounded first press");
  expect_buttons(509, ORBIS_PAD_BUTTON_SQUARE, "unbounded first press end-1");
  expect_buttons(510, 0, "unbounded gap");
  expect_buttons(700, ORBIS_PAD_BUTTON_SQUARE, "unbounded second press");
  expect_buttons(99900, ORBIS_PAD_BUTTON_SQUARE, "unbounded far future press");
  expect_buttons(99915, 0, "unbounded far future gap");
  expect_buttons(100000, ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3, "l3+r3 chord (settings menu) start");
  expect_buttons(100019, ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3, "l3+r3 chord end-1");
  expect_buttons(100020, 0, "l3+r3 chord end");
  fprintf(stderr, "[pad test] steps parsed: %d, failures: %d\n", g_pad_script_steps, g_failures);
  return g_failures ? 1 : 0;
}
