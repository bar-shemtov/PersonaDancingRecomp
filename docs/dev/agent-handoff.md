# Start here for development

Reviewed 2026-12-27. This is the current review for [AGENTS.md](../../AGENTS.md).
Use it with the [strategy](strategy.md) and the latest merged PR for your area.
The [historical reviews](../reviews/README.md) record what happened on earlier builds.
Older commit IDs, paths and Actions runs can predate the current history.

## First five minutes

1. Check the checkout and destination before making changes.

   ```sh
   git status --short --branch
   git remote -v
   git fetch origin
   git log --first-parent --oneline -5 origin/main
   gh repo view --json url,visibility,defaultBranchRef
   gh pr list --state merged --limit 5
   ```

   The public upstream is [PersonaDancingRecomp](https://github.com/bar-shemtov/PersonaDancingRecomp).
   The original private checkout has a different history. Never push private branches,
   backups, tags or a mirror to the public repository. Start public changes in a clean
   clone of the public upstream. Verify your commit identity before committing.
2. Read the nearest scoped instructions, choose one outcome below or use the assigned
   task, and state what would prove it. Follow the [PR workflow](git-workflow.md).
   Keep user changes intact. A missing ignored directory is normal in a fresh clone.
3. For documentation, run `python3 tools/check_foundation.py`. For builds, start with
   `python3 tools/bootstrap.py --check`, then follow [building](building.md).
   Use [testing](testing.md) to select the relevant checks. Keep toolchain downloads
   explicit and use `GOTOOLCHAIN=local` for Go.

## What has been demonstrated

| Gate | Evidence and limit |
| --- | --- |
| Profile | P3D US CUSA12636 01.00 and P5D US CUSA12380 01.00, each with its own hooks. The P3D one: match the prepared executable SHA-256 and individual hook instructions in [the profile](../../runtime/boot/p3d-cusa12636-hooks.json). |
| Translation, compile and link | The full executable was translated ahead of time and linked for macOS and iPhoneOS. The [CPU slice](../../archive/docs/m2-status.md) covered one leaf with 412 comparisons. Neither result establishes general AMD64 correctness. |
| Execution, boot and play | [Mac playtest](../reviews/0006-p3d-boot-runtime.md) reached songs and saves. [iOS testing](../reviews/0014-ios-port.md) and [later controls](../reviews/0015-menus-and-cleanup.md) include iPad and iPhone play. [Setup](../reviews/0020-launcher-and-ios-boot-fixes.md) and [native settings](../reviews/0021-ios-settings-and-iphone-duo.md) have separate user reports. |
| Linux x86-64 | A local `-O2` build on Nobara 44 (AMD RADV, Wayland, PipeWire) reached the first story dialogue with scripted input on 2026-12-19. A song, a physical controller, audible output and saves are untested. See the [Linux port](linux-port.md). |
| Device evidence | Duo reached the main menu. Five GPU timeouts on iOS 27.3 remain unresolved. Verify portrait and folding on hardware. Check the [device matrix](ios-device-checklist.md). |
| Automation | [CI](testing.md#ci) exercises game-free fixtures and relaxes selected real-time deadlines. [Release](release-process.md) builds and scans the launcher. Neither runs the game. |
| P5D | US CUSA12380 01.00 (prepared ELF `7f06b9d2…`) with the ported P3D features. The user completed songs on macOS and played it on Linux. See the [P5D plan](p5d-plan.md) progress. Never reuse P3D addresses or claims of compatibility without P5D evidence. |
| Combined games | Each game plays the other's songs with its dancers and outfits, and both games' add-ons. See [combining the games](combined-games.md) for the checks made and the limits. Known songs, dancers, modifiers, items and addresses are in [game IDs](game-ids.md). |
| Persona 4's songs | P3D plays the songs of P4D US CUSA12112 01.00 with their dancers, outfits, accessories, voices, results and saves, on macOS and in a build of the packaged launcher. On an iPhone Air the app starts with them and lists them; there is no record of a whole song there. P5D as the base is not supported. See [Persona 4's songs](persona4.md). |

For CONFIG and shared pad/list code, start with the [function guide](p3d-functions.md)
and [hook index](p3d-hook-index.md). Scripted Linux runs opened all four PORT
pages and saved a changed binding. Check the new setup flow, page routing and
return to the game on macOS, iPhone and iPad. Exercise cancellation and existing
saves with disposable folders. Prior Apple gameplay reports predate these edits.

## Recommended work, in order

[Open work and technical debt](open-work.md) is the full list, with what the user wants next at its top. Keep it up to date.

The user's current goal is one game with the features of both. Its open questions and the first step
are in [combining the games](combined-games.md#towards-one-game). The items below are independent of it.

1. **Protect audio decoding from malformed input.** [Review 0023](../reviews/0023-blind-evaluation-fixes.md)
   and [the AJM fixture](../../tests/runtime/ajm_fixture.c) describe invalid memory access
   in the pinned LibAtrac9. The fixture screens candidates in a child process. Production
   links the decoder directly. Pin a corrected revision or a reviewed patch in the build
   flow. Both `macos_libatrac9` in `tools/package_macos_app.py` and `build_libatrac9` in
   `tools/ios_build.py` reuse an existing archive by filename. Test clean and warm builds
   and verify both archives change with the fix. Require malformed synthetic frames to
   fail safely under AddressSanitizer and valid PCM and superframe tests to stay green.
2. **Close the iOS verification gaps.** Align the 26.0 SDK check in `tools/bootstrap.py`
   with the 27.1 floor enforced by both IPA builders for iOS. Keep macOS and deployment
   targets separate. Test 26.x, 27.0, 27.1 and newer SDKs. On hardware, prioritize a
   complete song, background/resume, audio sync and fold transitions, and the shared
   settings menu that replaced the UIKit screen (touch, folder pickers, hidden on-screen
   controls; it was checked only on Linux, with the phone layout faked). Without a device,
   run `ios_sdk_test.py` and `view_area_test.py` and leave hardware checks open.
3. **Finish the partner picker.** In the boot overlay, `ms_chara_hit` rejects lists
   longer than eight. Drag is the fallback. Find a reproducible long list and measure
   the first visible row before changing hit testing. The byte at `+0x20ce` is unproven.
   Extend `tests/runtime/game_mouse_test.py` and its fixture for eight and nine entries,
   scrolled boundaries and drag without confirmation. Confirm the selected partner
   in a real run. Keep the fallback if the geometry cannot be established.
4. **Measure timing before tuning.** Reproduce [save and transition dips](../user/settings-and-controls.md#known-limits)
   on the same build, hardware, frame cap and resolution. Capture frame intervals and
   audio underruns before, during and after each event. Compare against normal play
   and rerun the audioout and vblank tests on a real Mac with deadlines enabled.

## Working without chat history

- [Architecture](architecture.md) maps code ownership. For runtime changes, use the
  [overlay workflow](translator-overlay.md). Check for unrelated edits in the ignored
  translator checkout first. Changes there only reach another clone through the
  tracked patch. Reference checkouts and generated game sources are separate.
- The launcher uses the Go driver in `tools/recomp_builder`. Rebuild the Mac game
  before its iPhone/iPad action, which reuses translated code and rejects stale builds.
  The Python [developer path](building.md#build-from-source-ios) translates separately.
  Both personal IPAs contain game-derived data. Only the game-free launcher is shared.
- Use [isolated probes](testing.md#isolated-game-probes) for game evidence. Keep
  one instance running across the machine. Report scripted input separately from
  physical input. Never infer boot or gameplay from process lifetime.
- At a stopping point, record the branch, revision, changed files, exact checks and
  limits, outstanding failure and next command. Put private paths, raw logs, captures
  and save details only in ignored `local/agent-checkpoints/<task>.md`. Put reusable
  conclusions here or in the relevant guide and summarize verification in the PR.

### Starter prompt

> Read AGENTS.md, docs/dev/strategy.md and docs/dev/agent-handoff.md. Check the
> remote and latest merged work. Take the first unresolved item in the recommended
> list unless I assign another. State the acceptance checks, implement one bounded
> change, verify it and follow the GitHub PR workflow. Report exactly which stages
> ran and what remains unverified. Update the handoff if the evidence changes.
