# Start here for development

Reviewed 2026-12-18. This is the current review for [AGENTS.md](../../AGENTS.md).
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
3. For documentation, run `python3 tools/check_foundation.py`. For Apple builds, start with
   `python3 tools/bootstrap.py --check`, then follow [building](building.md).
   Use [testing](testing.md) to select the relevant checks. Keep toolchain downloads
   explicit and use `GOTOOLCHAIN=local` for Go.
   For Linux work, start with the [memory fixture proposal](linux-port.md#first-experiment).
   It needs no game files, Go toolchain or graphics SDK.

## What has been demonstrated

| Gate | Evidence and limit |
| --- | --- |
| Profile | P3D US CUSA12636 01.00 only. Match the prepared executable SHA-256 and individual hook instructions in [the profile](../../runtime/boot/p3d-cusa12636-hooks.json). |
| Translation, compile and link | The full executable was translated ahead of time and linked for macOS and iPhoneOS. The [CPU slice](../../archive/docs/m2-status.md) covered one leaf with 412 comparisons. Neither result establishes general AMD64 correctness. |
| Execution, boot and play | [Mac playtest](../reviews/0006-p3d-boot-runtime.md) reached songs and saves. [iOS testing](../reviews/0014-ios-port.md) and [later controls](../reviews/0015-menus-and-cleanup.md) include iPad and iPhone play. [Setup](../reviews/0020-launcher-and-ios-boot-fixes.md) and [native settings](../reviews/0021-ios-settings-and-iphone-duo.md) have separate user reports. |
| Device evidence | An Xcode 27.2 build was installed on an iPhone Duo in October. No gameplay or fold transition on that hardware was reported. Check the [device matrix](ios-device-checklist.md). |
| Automation | [CI](testing.md#ci) exercises game-free fixtures and relaxes selected real-time deadlines. [Release](release-process.md) builds and scans the launcher. Neither runs the game. |
| Linux x86-64 | [Nobara inventory and tool builds](linux-port.md#evidence-and-limits) only. The three tools were cross-compiled on macOS. Linux execution, game compilation, linking, boot and play remain unverified. |
| P5D | Package metadata only. Start with independent plaintext validation and a separate executable profile. Never reuse P3D addresses or claims of compatibility. |

The last changes before this review fixed the iOS graphics build after SDK changes,
classified paused vblank ticks by game time, and accepted Homebrew rebuild suffixes
on pinned versions. These changes are included in the source snapshot. The results
above are historical. Record new runs against their own commits.

## Recommended work, in order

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
   complete song, background/resume, audio sync and fold transitions. Without a device,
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
