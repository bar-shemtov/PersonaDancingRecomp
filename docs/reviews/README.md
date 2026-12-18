# Local PR records (history)

Records 0001-0025 document how each task branch was reviewed and merged locally,
before the project moved to GitHub pull requests on 2026-10-25. New reviews live in
the pull request description; see [the Git workflow](../dev/git-workflow.md). These
records stay as history: each captures the task branch, acceptance, actual checks,
review findings, and integration decision, and states whether the review was a
self-review.
References to `local/` paths (logs, checkpoints, the patched translator checkout) point to the
maintainer's ignored working folders; they are not part of the repository.

The public snapshot keeps the historical scope, findings and verification. Private
base and range lines and old Actions links are omitted. Labels such as
`checkpoint-001` distinguish earlier project revisions within these records and
the archive. They are not Git refs. Third-party source pins remain unchanged.

## Records

- [0001 — Project foundation](0001-project-foundation.md)
- [0002 — P3D dump intake](0002-p3d-dump-intake.md)
- [0003 — Genuine P3D AOT execution](0003-p3d-aot-slice.md)
- [0004 — Running macOS slice app](0004-macos-slice-app.md)
- [0005 — Full P3D macOS translation](0005-full-macos-recomp.md)
- [0006 — Boot the full P3D executable to playable on macOS](0006-p3d-boot-runtime.md)
- [0007 — Fix P3D audio crackle and frame pacing; profile menus](0007-p3d-audio-perf.md)
- [0008 — P3D menus at 60 fps on the shadPS4 backend](0008-p3d-menu-perf.md)
- [0009 — Default fast build, launcher, perf overlay, feature roadmap](0009-p3d-user-build.md)
- [0010 — In-game settings menu, phase 1](0010-p3d-config-menu.md)
- [0011 — Controller remapping and DLC listing](0011-p3d-controls-dlc.md)
- [0012 — Render resolution, DLC folder setting, quit prompt](0012-p3d-resolution-dlc-config.md)
- [0013 — Cursor-aware mouse in the game's menus, save folder, window mode](0013-p3d-game-mouse.md)
- [0014 — iOS port: P3D runs on an iPad and an iPhone](0014-ios-port.md)
- [0015 — Pointer support for the remaining menus, touch scratch, test cleanup](0015-menus-and-cleanup.md)
- [0016 — 120/240 Hz during songs; FSR 1, anisotropic filtering and FXAA](0016-high-frame-rate-and-graphics-options.md)
- [0017 — iOS without the memory entitlement, GPU lockup fix, keyboard, pause button](0017-ios-no-entitlement-and-input.md)
- [0018 — Record the decision to drop MetalFX](0018-drop-metalfx.md)
- [0019 — Game-free macOS app, personal IPA flow, README, credits and license](0019-distribution.md)
- [0020 — Launcher and iOS boot fixes from the first user test](0020-launcher-and-ios-boot-fixes.md)
- [0021 — Native iOS settings screen, phone-sized overlay, iPhone Duo support](0021-ios-settings-and-iphone-duo.md)
- [0022 — Repository reorganization before the public release](0022-repo-reorganization.md)
- [0023 — Fixes from the blind first-user evaluation](0023-blind-evaluation-fixes.md)
- [0024 — CI checks and nightly releases of the game-free macOS app](0024-ci-release-workflow.md)

## Notes

- Records quote paths as they were when written; later reorganizations may have moved
  them. Paths under `local/` (logs, checkpoints, build outputs) are ignored by Git and are
  not distributed with the repository.
- Documents moved in the repository reorganization: `docs/macos-app.md`, `docs/ios-app.md` and
  `docs/dump-intake.md` (now `docs/user/preparing-your-game.md`) are under `docs/user/`;
  `docs/strategy.md`, `docs/reference-assessment.md`, `docs/git-workflow.md` and
  `docs/ios-device-checklist.md` are under `docs/dev/`; `docs/full-macos-status.md`,
  `docs/boot-continuation.md`, `docs/intake-status.md` and `docs/features-roadmap.md`
  (now `archive/docs/features-design.md`) are under `archive/docs/`; `docs/skill-validation.md` is
  `.opencode/skills/VALIDATION.md`.
- Most records are self-reviews by the agent that did the work, as each one states.
