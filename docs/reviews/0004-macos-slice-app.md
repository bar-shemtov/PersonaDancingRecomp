# Local PR 0004 — Running macOS slice app

- Branch: `feat/macos-slice-app`
  (including this record)
- Reviewer: implementing agent, **self-review**
- Date: 2026-10-10

## Scope and acceptance

Launch a macOS ARM64 app that links and executes the validated P3D function
`0x7790`, then shows the fixture report. This is not the iPhoneOS MVP.

**Acceptance met:** `P3DSlice.app` launched, retained `_fn_0x7790`, and reported
4/4 fixture passes. The process was still running after `open`.

## Changes

- `checkpoint-015`: thin AppKit host, bundle metadata, reproducible local build/launch
  script, and milestone notes.
- This record: review and integration decision.

## Verification

| Check / command | Actual result | Limits |
| --- | --- | --- |
| `python3 tools/build_macos_slice_app.py --launch` | App built, ad-hoc signed, executed, and opened | Local ad-hoc signature only; no Developer ID or iOS signing |
| Direct `--run-and-exit` | Four cases passed, including zero, `1`, and bit 63 | Same leaf already checked more broadly in M2; not a new semantic oracle |
| `lipo`, `vtool`, `nm`, `codesign -dv` | ARM64, platform MACOS, translated symbol retained, app bundle | Not an iPhoneOS binary |
| `pgrep` | Process 93319 running from the app executable | A visible window was launched; screenshot review was not captured |
| `python3 tools/check_foundation.py` | Passed | Static checks |
| Branch range whitespace check | Passed; base unchanged | Self-review |

The app bundle stays under ignored `build/macos/`. No game bytes were committed.

## Findings

The first compile failed because the generated prototype needed `GuestContext`
and unused entry labels are expected in the lifter output. The host include and
existing unused-label suppression fixed that before the successful launch. No
signing identity was added or changed.

## Integration decision

**Ready for serial `--no-ff` integration.** The running app can be quit by the
user. Next technical MVP remains iPhoneOS linkage of this same slice.
