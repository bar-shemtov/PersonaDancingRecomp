# 0009: iPhone GPU lockups with the Metal HUD; 120 Hz presentation on iOS

Status: proposed (2026-10-14). Investigation by one agent on `feat/ios-no-entitlement`; not an independent
review. Device testing was stopped early (the phone was needed); the HUD guard is built but not yet run on
a device.

## 1. Symptom

iPhone Air (iOS 27.0.1), build `noent-final` signed without the Increased Memory Limit entitlement (compact
layout, decision 0008), `frameRateCap=120`, `renderHeight=540`, `metalHud=1`, `scalingFilter=1`: about a minute
into a song `vk_scheduler.cpp:241 SubmitExecution: Device lost during submit` in `Presenter::Present`. The
device's `gpuEvent` report: `restart_reason 4` "firmware-detected lockup", `signature 576`, `guilty_dm 0`,
`command_buffer_trace_id -1` (no guilty command buffer). During the song the log showed `present clock 120 Hz`
but 60 flips per second.

## 2. Runs (iPhone Air, scripted taps to a song, all note buttons every 50 ms; logs under the ignored
`local/ios-signing/device-logs/`, reports in `.../crash/`)

| Condition | Runs | Lockups |
| --- | --- | --- |
| `MTL_HUD_ENABLED=1` at launch (metalHud), compact layout, builds `noent-final`, `lock-1`, `lock-3` | user run, R2, R4, R5, L1, S1c, b1-b4 (about 33 min) | 4: user (86 s, song), R2 (13 s, logos, present clock 60 Hz), L1 (132 s, settings menu just opened, 60 Hz), b3 (216 s, result screen, 60 Hz) |
| HUD on, 16G layout (with the entitlement) | R3 (75 s, boot only) | 0 (one short sample) |
| HUD off, compact layout, same builds and settings | R1, v1, v2, n1-n3 (about 23 min, full songs, settings menu opens) | 0 |

Every gpuEvent report has the same signature. The lockups happen at the 60 Hz present clock as well, so the
120 Hz clock is not required. Toggling the settings menu 31 times with the HUD on (S1c) did not trigger one.
At about 1 lockup per 5 minutes with the HUD, 0 in 23 minutes without it has a probability of about 6% by
chance; the attribution is strong but not proven.

Excluded or not supported by the runs:
- 120 Hz present clock: lockups at 60 Hz (R2, L1, b3).
- KosmicKrisp never adding `CAMetalLayer.residencySet` to its Metal 4 queue on iOS (the condition in
  `wsi_common_metal_layer.m` tested only the macOS deployment target): fixed (section 4), but b3 locked up
  with the fix.
- Memory: `phys_footprint` 1.2-1.76 GB with 1.6-2.2 GB still available (`os_proc_available_memory`) up to the
  lockups; no `FATAL` from the guest allocators.

Mechanism (hypothesis, not observed directly): the HUD draws into the layer's drawables from its own command
queue, while KosmicKrisp synchronizes the same drawables on its Metal 4 queue (`waitForDrawable`, commit,
`signalDrawable`, then a CPU `[drawable present]`). A GPU-side wait between the two queues that never resolves
fits a firmware lockup without a guilty command buffer. The Metal error code was not obtained: the new
error-only debug messenger printed nothing before the abort.

## 3. Decision

- iOS never enables Apple's Metal HUD: `ps4_settings_configure_metal_hud` (overlay
  `modules/libSceVideoOut/ps4_settings_menu.m`) unsets `MTL_HUD_ENABLED`, logs
  `[settings] Apple Metal HUD not enabled on iOS ...` when the setting asks for it, and reports the HUD as not
  live to the menu. macOS is unchanged. The frame counter overlay (`showFpsCounter`) remains.
- 120 Hz on iOS: a `CADisplayLink` (overlay `ps4_ios_host.m`, `PS4DisplayRate`) whose callback sets
  `preferredFrameRateRange` from `ps4gpu_present_hz()` (80-120 preferred 120 during songs at cap 120, else 60;
  clamped to the screen maximum) and logs `[ps4-ios] display refresh request N Hz`. Without it the layer stayed
  at 60 Hz. Measured with it: 110-117 presents per second in light song parts.
- Kept: the KosmicKrisp residency fix (Apple's header requires the layer's residency set for rendering into or
  presenting drawables), the error-only debug messenger and the present log (section 4).

## 4. Implementation

Tracked: `runtime/gpu/kosmickrisp/b628375-ios.patch` (residency set on iOS 26+);
`runtime/gpu/shadps4/c9018ee-ps4gpu.patch` (`CreateErrorCallback`: debug-utils messenger for driver errors when
validation is off); `runtime/gpu/ps4gpu/presenter.{h,cpp}` (presents and time blocked in
`vkAcquireNextImageKHR`); `runtime/gpu/ps4gpu/ps4gpu.cpp` (`LogPresentStats`: once per second while the
present clock is above 60 Hz, or always with `PS4GPU_PRESENT_STATS=1`: presents, drawable wait, footprint and on
iOS the available memory). Overlay: `ps4_ios_host.m` (display link), `ps4_settings_menu.m` (HUD guard).

Builds: `generated/ios/lock-1` (diagnostics), `lock-2` (+ residency), `lock-3` (+ display link; installed on the
iPhone, signed without the entitlement), `lock-4` (= `lock-3` + HUD guard, relinked from a copy of `lock-3`'s
sources; not signed, not run).

## 5. Open issues

- Run `lock-4` with `metalHud=1` in the config (original settings) for at least 20 minutes, two different
  songs; expected: the HUD message and no lockup.
- The HUD-off evidence is statistical (section 2). If a lockup appears without the HUD, test the 16G layout
  and `scalingFilter=0` next, and get the Metal error (the messenger did not print it).
- Performance at real 120 Hz on the iPhone Air: 113-117 presents/s for the first seconds of a song, then 45-60
  (drawable wait 0.2 ms, so GPU, CPU or thermal bound), average 55-56 over the song, where cap 60 held 60. Cap
  120 is not an improvement on this phone in heavy scenes.
- The settings menu still offers the Apple Metal HUD checkbox on iOS; it now has no effect there.
- The present clock (60.000 Hz) and the panel (about 59.98 Hz) drift: the drawable wait ramps from 0 to about
  12.7 ms over about 36 s and wraps (one late frame per wrap). Not linked to the lockups.
