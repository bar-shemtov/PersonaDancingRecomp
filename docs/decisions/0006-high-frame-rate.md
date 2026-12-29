# 0006: Frame-rate caps above 60 Hz (120 / 240) for P3D

Status: proposed (2026-10-14). Self research and implementation by one agent on branch
`feat/high-framerate`, not an independent review. macOS verified by probes; iOS builds only (no device
run).

## Decision

P3D runs its frame loop as fast as its flips are presented, but only part of the game is timed by the
clock. The song clock, note scroll, judgement and the dancers follow the audio; the main loop's dt follows
wall time; the menus, the HUD tweens and the judgement pop-ups step once per frame. So:

- `[display] frameRateCap` accepts 30, 60 (default), 120 and 240 (`PS4_FRAME_RATE_CAP` too).
- 120 and 240 apply **only while a song is played**: while the notes' clock (P3D 0x189b1f) moved in the
  last 250 ms. Menus, movies, the pause menu and the result screen stay at 60 and keep their speed. Until
  2026-12-29 the note-input branch decided it, which View Perfect Play and replays never reach.
- 30 applies **in the whole game, at its normal speed** (2026-12-29, see "30 pictures per second"). Before, menus ran at half speed.
- The guest-visible vblank stays 60 Hz.
- Above 60 Hz the song's times are made continuous (2026-12-26, see "Smooth motion"). The first version left
  them as the game makes them, in whole 1/60 s steps, and so showed most 3D pictures twice.

Ranked options from the task:

| Option | Result |
| --- | --- |
| (A) full-game high rate with the time step rescaled | Not bounded: the frame-stepped consumers are UI code spread over the executable (213 code references to `30.0f`, 108 to `60.0f`, 38 to `1/60`), not one dt variable. Rejected for menus. |
| (A, partial) high rate during songs only | **Chosen.** Song sync, judgement and dance motion measured identical at 60 and 120 (below). Cosmetic cost: the HUD intro slide-in and judgement pop-ups run faster. |
| (B) frame interpolation (MetalFX frame interpolator) | Rejected: needs per-pixel motion vectors and depth from the renderer; the shadPS4 path produces neither for the game's draws, and interpolating a UI-heavy rhythm screen without them smears notes and text. |
| (C) present-only 120 Hz with the game at 60 | Non-solution: every frame shown twice, no smoothness gain; latency gain at most half a 60 Hz frame. Not offered. |

## Evidence

Executable: CUSA12636 `eboot.elf`, SHA-256 `b3946a655dee4f8584c7621e038f667d85545bede4b1a825923ab4e5e4a684b4`.
Static analysis: `llvm-objdump` of the ELF and the translated `generated/p3d/menus-1/code_*.c`. Runtime: dev
builds `generated/p3d/hfps-dev-1..3` (extra development hooks, local only), final build `generated/p3d/hfps-1`,
probes under `local/p3d/boot/hfps-*` on the M1 Pro (built-in XDR display, 120 Hz).

### How the game times a frame (static)

- Main loop `0x295a40`, body `0x295d00..0x295f79`: `sceKernelGetProcessTime` before and after the system
  events; `dt = delta / 1e6` (constant `0x4c2924` = 1e6) is stored at `0x983d50+8` (`0x295e92`), added to the
  total at `+4`, frame counter `+0xc` incremented (`0x295f46`). No clamp in the loop.
- Update: `0x22c880` passes dt to the task scheduler `0x272930`, which calls every task as
  `task->update(task, dt)` (`0x272c53`). Task start delays count frames (`dec [task+0x28]`, `0x2729f7`).
- Render and flip: `0x22c8a0` -> `0x28d3b0`: waits for the GPU end-of-frame label (`0x296dc0`, `0xdeadbeef`),
  reads `sceVideoOutGetFlipStatus`, and calls `0x296bb0` every frame with the fps setting at `0x983d50+0x2c`
  (always 60 here): `sceVideoOutSetFlipRate` 30 -> 1, 20 -> 2, 15 -> 3, else 0. The loop is paced by buffer
  release (the presented flip), not by vblank events. A vblank-wait path (`0x2b65f0`, two vblank events)
  runs only in mode 3 of `0x934e84`, not seen in play.
- Other clocks used by the executable: `sceKernelReadTsc` (7 call sites, e.g. `0x1152f10`), `clock_gettime`
  (`0x1440b90`), `gettimeofday` (`0x1414530`), `sceKernelGetProcessTimeCounter` (`0x398b50`).
- Song sequencer (`musical_note_sequencer/mnsProcess.c`, `0x1942e0`, object in `r13`): `+0x228` float song time
  in seconds, `+0x240` audio position in samples, `+0x234` a 60-per-second tick counter derived from the song,
  `+0x440` a frame counter (`inc` at `0x194353`).

### Runtime (macOS, M1 Pro)

| Probe | Result |
| --- | --- |
| boot, cap 60 / 120 / 30 (`hfps-r60/r120/r30`, 1 s window captures) | 60: 60 frames/s, dt 16.7 ms. 120 (present clock 120 Hz everywhere, dev build): 109-114 frames/s, Metal HUD 110.8 FPS, frame interval 9.03 ms; game dt sum = wall time. Logos 1 s each at 60 and 120, 2 s each at 30; the opening movie at 30 runs at half speed. |
| dt scaled x2 and x0.5 at 60 (`hfps-dt2.0/0.5`) | logo and movie timing unchanged: the main-loop dt does not drive movies; at 30 they are limited to one movie frame per game frame. |
| sequencer fields per second, song "MAZE OF LIFE", 60 vs 120 (`hfps-s60/s120`) | song time +1.00 s/s and audio +48.5 k samples/s at both; frame counter +61/s vs +103..110/s. With no input the song failed at song time **7.51 s in both runs** (445 vs 775 frames): judgement and gauge follow the song clock. |
| frames dumped at equal song time (`hfps-t60/t120`, `hfps-u60/u120`, sheets in the agent scratchpad) | background, notes, MISS markers and the two 3D dancers' poses identical at song time 1..14 s. Faster at 120: the song title card and the HUD ring slide-in (about 1 s of song time earlier), and MISS pop-ups disappear sooner. |
| final build `hfps-1`, song "changing me", cap 60 vs 120 (`hfps-f60/f120`) | cap 120: present clock 60 Hz through boot and menus (60 frames/s), `[ps4gpu] present clock 120 Hz` at the first note-input frame, 87-111 frames/s during the song, back to 60 Hz when note input ends. Note input -> result screen: **16.15 s at cap 60, 16.13 s at cap 120**. No FATAL/ERROR. |
| `ps4gpu_seam_test` | 60 Hz cadence unchanged (16.6666 ms, 299/299 one-tick); cap 120 with gameplay marks: 231/231 one-tick intervals, mean 8.3333 ms; back at 60 Hz 250 ms after the last mark. |

Interpretation of the user's observation "the 30 FPS cap halves the game speed": confirmed for menus,
logos and movies (they step once per frame); a song keeps its music timing at 30 (song clock from audio).

## Implementation

- `runtime/gpu/ps4gpu/ps4gpu.cpp`: present clock of `hz` ticks per second (60, 120, 240; tick n at
  `n * 1e9 / hz` on the 60 Hz epoch, so every guest vblank is also a present tick). Guest flip rate 0 = one
  flip per present tick; rate r > 0 keeps the PS4's wall time (`(r + 1) * hz / 60` ticks). `PresentHz()` uses
  the cap only before `g_high_rate_until_ns`; `ps4gpu_high_rate_frame()` extends it by 250 ms (game clock, so
  a host pause does not expire it). A rate change resets the tick index (logged once per switch).
- Runtime overlay (`local/ps4recomp-full/pkg/runtime`): `core/ps4_config.{c,h}` accept 120/240;
  `modules/libSceVideoOut/ps4_frame_time.{h,c}`: dt hook at `0x295e92` (checks `r14 == 0x983d50`, aborts
  otherwise; `PS4_FRAME_TIME_TRACE=1` logs frames, dt and the present clock once per second) and
  `ps4_frame_rate_song_frame()`; `modules/libScePad/ps4_p3d_menu_mouse.c`: the existing note-input hook
  (`0x194424`, reached only while the sequencer runs, not paused, not a replay) calls it every frame.
- `runtime/boot/p3d-cusa12636-hooks.json`: + `0x295e92`; reason of `0x194424` extended.
- Settings menu (`runtime/gpu/ps4gpu/menu.cpp`): 30 / 60 / 120 / 240 radios with the "songs only" note.
- iOS: `platform/apple/ios/Info.plist` sets `CADisableMinimumFrameDurationOnPhone` (iPhone needs it for
  more than 60 Hz; iPad ignores it).

## Smooth motion (2026-12-26)

Players found 120 less smooth than 60. The game rounds the song time to 1/60 s in three places, and the audio
position it starts from is itself uneven from frame to frame. Of 399 pairs of consecutive frames of song 101
at cap 120, 80 had the same picture. Now 0 have. The hooks are in `ps4_frame_time.c` and act only while the present
clock is above 60 Hz; at 60 and 30 the game's own values are used.

| P3D | P5D | What it does |
| --- | --- | --- |
| `0x66280` | `0x693c0` | Time of the dancers, camera and stage: advances by whole display ticks and follows the audio slowly (3 % of the distance per frame; a jump of 0.1 s or a pause is taken over at once). |
| `0x189b1f` | `0x18caef` | The notes' time, the same. |
| `0x63edf`, `0x63f0e` | `0x6701f`, `0x6704e` | The scene update rounds the time a second time; keeps it continuous. |
| 12 sites from `0x224b18` to `0x226c52` | `0x227608` to `0x229742` | Animation keys: no blend between two keys one 1/60 s step apart. |

The last row is for camera cuts. The camera's track has keys 1/60 s apart only at its cuts (100 of 2,270 intervals in song
101); the dances have a key every 1/30 s or less often. The game's whole steps never fall between the two keys
of a cut, a continuous time does, and then one frame shows the camera halfway between two shots.

Checked on the Mac at 540p, with every frame saved:

| Song | Camera cuts | Frames halfway in a cut | Song time |
| --- | --- | --- | --- |
| 101 (P3D) | 6 | 0 (nearly every cut without the last row) | even in every frame |
| 205 (P5D's song in P3D) | 8 | 0 | even in every frame |
| 118 (full cast) | not counted | not counted | even in every frame, within 8 ms of the audio |

`tests/runtime/frame_time_test.py` checks the clock and the key rule. The notes' time stays within a few
milliseconds of the audio; judgement with real hits at 60 and 120 has still not been compared.

A song that cannot hold the cap (heavy songs on phones) still shows some frames longer than others. Its motion is
right for the time each frame is shown, but a steady 60 can look calmer.

## 30 pictures per second

The owner asked for a mode for weaker phones that covers the whole game, as the PS Vita version does.

- The main loop moves everything in one call (P3D 0x22c880, the task scheduler) and draws in another (0x22c8a0). At 30 the first runs twice
  per picture, with half the time each. Every task sees the 60 steps per second it was made for: menus, movies, the display of
  a song, the pad, judgement. The GPU's work and the drawing part of the CPU's halve; the tasks cost as much as at 60.
- Tasks also queue what is to be drawn (0x261320, 0x2615b0, 0x261790, and models at 0x25d520). In the first run these add nothing.
  `PS4_HALF_RATE_TRACE=1` names what was queued in the first run only. Seen so far: the last step of pictures that go away.
- Between the runs comes what else the main loop does once per picture: the game's own function (0x1d42b0), which counts the time played,
  and the wait for the worker threads (0x281ea0). Without the wait a SOCIAL conversation
  crashed: a thread still read a motion that the second run had freed.
- 120 in menus stays out: it would need steps of half the size, and menus count whole ones. Showing each step twice looks the same as 60.

Code: `pkg/runtime/games/p3d/p3d_half_rate.c`.

## Displays and budget

- Built-in ProMotion (M1 Pro MacBook Pro, iPad Pro M5, iPhone Air) shows up to 120 Hz; 240 needs an external
  240 Hz monitor on the Mac. macOS presented 110 FPS through the FIFO swapchain without a display-link hint.
- At 1080p the M1 Pro reached 87-111 frames/s in a song (GPU about 8-12.5 ms); 120 needs a lower render
  resolution (`[display] renderHeight`) there, more so on the iPhone (15-20 ms at 60 today). 240 Hz means
  4.2 ms per frame; no tested device reaches it with this renderer. When a song does not reach the cap the
  game still runs at correct speed (its timing does not depend on a steady rate).

## Risks and open issues

- Frame-stepped effects during songs: the HUD intro, judgement pop-ups and other per-frame effects run up to
  cap/60 times faster. Only cosmetic in the probes; not every song effect was inspected.
- Judgement was compared without input (all misses). A scripted-input run with real hits at 60 vs 120
  (judgement counts) is still open; input is sampled per frame, so higher rates should only reduce latency.
- iOS: the iPhone Air stayed at 60 presents per second at cap 120 until a `CADisplayLink`
  `preferredFrameRateRange` request was added (decision 0009, which also covers the GPU lockups seen with
  the Metal HUD and the iPhone's 120 Hz performance).
- The present thread's time-constraint policy keeps the 60 Hz period (computation 8.3 ms); fine in the
  probes, revisit if 240 Hz presents are late.
