# Orbis fiber service validation

`runtime/modules/libSceFiber/ps4_fiber.{c,h}` implements project-owned native
stackful continuations around statically compiled guest callbacks. The two sources
are mirrored into `local/ps4recomp-full/pkg/runtime/modules/libSceFiber/` (and are
part of `runtime/boot/p3d-boot.patch`, which also carries the NID bindings in
`pkg/emitter/shims.go`; the earlier separate `fiber-bindings.patch` no longer
exists). Existing emitter code generates shim declarations from these maps. The
CLI scans runtime directories recursively, so regeneration includes the C source.

## ABI and provenance

ABI definitions, signatures, errors, SDK threshold, and NIDs were adapted from
the read-only shadPS4 revision
`c9018ee9635ee631520c96188c98660c78c1ee53`, specifically
`src/core/libraries/fiber/{fiber.h,fiber.cpp,fiber_error.h}` and the `FW_350`
constant in `src/common/elf_info.h`. Copyright 2024–2025 shadPS4 Emulator Project,
GPL-2.0-or-later; its license remains in `references/shadPS4/LICENSE`.
These sources and the binding overlay are distributed under GPL-2.0-or-later.
No reference continuation assembly was copied. No fiber implementation was found
in the local bloodborne_pc checkout. References were not changed.

The initial boot import `hVYD7Ou2pCQ` is `_sceFiberInitializeImpl`, mapped to the
eight-argument Initialize wrapper: RDI object, RSI name, RDX guest entry, RCX init
argument, R8 guest stack, R9 size, `[RSP+8]` option pointer, `[RSP+16]` SDK version.
The internal-option variant has flags at `[RSP+16]` and version at `[RSP+24]`.
All 15 reference NIDs and their named aliases are bound. Initialize, Finalize,
Run, Switch, ReturnToThread, GetSelf, option initialization, context attachment,
GetInfo, Rename, size-check control and thread frame-pointer lookup have real
implementations.

## Continuation contract

- On AArch64 hosts (macOS, iOS, the iOS simulator) a statically assembled switch
  in `ps4_fiber.c` (`ps4_fiber_host_switch`, file-scope assembly, no run-time code
  generation) saves and restores the AAPCS64 callee-saved state: x19-x28, x29,
  x30, sp and d8-d15. x18 is not touched; FPCR/FPSR stay host-thread state. A new
  continuation starts in `ps4_fiber_host_start` with a zero frame pointer and
  link register. Return addresses are not signed: an arm64e build is a compile
  error. Reason: iOS has no working `getcontext` (measured on an iPad Pro M5,
  `FATAL: libSceFiber: getcontext failed`). Other hosts, and builds with
  `-DPS4_FIBER_UCONTEXT`, use `getcontext`/`makecontext`/`swapcontext`.
- Native C frames stay on the same host pthread. A fresh host continuation stack
  is 2 MiB with two guard pages; its pages are read/write, never executable. The
  guest stack is the supplied guest-address range, independent of that host stack.
- Entry receives init/run arguments in guest RDI/RSI. Guest RSP starts at stack
  end minus eight, with a zero return sentinel, so entry RSP is 8 modulo 16.
  Entry return aborts, consistent with Orbis' non-returning entry contract.
- Each suspension snapshots the CPU prefix of `GuestContext` and its active
  native unwind chain. It does not copy process state, mutexes, allocations or
  guest-thread TLS keys. FS/GS bases remain logical-thread state. Resumption
  restores the suspended registers and unwind chain, writes the new run argument
  to the requested guest output, and completes the shim's guest return slot.
- GetSelf returns a guest object address. No host continuation pointer is stored
  in the guest object. Run returns the last yielding fiber's real return argument,
  including when a different fiber was reached through Switch.
- Registry transitions are mutex-protected; the mutex is released before guest
  execution or switching. Fibers retain the same `GuestContext`, pthread and
  `g_current_ctx`, preserving pthread lock ownership and host TLS.
- Finalize discards an idle suspended continuation and marks the guest object
  terminated. Metadata retains the terminated state so repeat Finalize/Run returns
  the state error; a later Initialize can reuse that object. Active/self switching
  yields the state error; Run from a fiber and
  fiber-only operations outside a fiber yield the permission error.

## Checks and observed results

Run from the repository root:

```sh
python3 tests/runtime/fiber_test.py [--sync] [--simulator UDID|auto|none] [--skip-go]
```

`--sync` copies only the two owned runtime sources into the local translator.
Without it, the runner checks mirror equality. A Go overlay exposes the tracked
binding test to the local emitter package without creating another emitter file;
the runner runs the 15-NID/name lookup test and Go vet with
`GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off`.

The fixture has eleven process cases:

- callback entry with two arguments, guest RSP alignment and return sentinel;
- nested C frame and unwind-chain survival across yield and A→B→A switching;
- 1,000 additional yields/resumes with exact thread-stack restoration;
- independent fiber GPR/vector/flag/FPU state, guest stack locals, return/run
  output writes, shared TLS keys, GetSelf and saved thread RBP;
- pthread identity and mutex lock/unlock across suspension;
- Initialize stack extras, validated options, old/new SDK flags, internal flags,
  context minimum/alignment, metadata, Finalize and active-state rejection;
- attach-and-run and attach-and-switch with explicitly supplied guest contexts;
- `host` (AArch64): the fiber runs outside the pthread's stack with 16-byte
  alignment; an assembly helper loads eighteen values into x19-x28 and d8-d15 and
  checks them after a yield, after a fiber-to-fiber switch and, on the thread,
  after `sceFiberRun`, while the other side holds different values; `longjmp`
  inside a fiber; a SIGSEGV handled on the fiber stack (as the GPU page tracker
  does); one MiB of host stack depth;
- explicit SIGABRT diagnostics for contextless execution, cross-thread migration,
  returned entries, unknown callback targets and corrupted stack guards.

Observed on 2026-10-13 (Xcode 27.1, macOS 27.0, arm64), 50 checks passed:

| Where | Result |
| --- | --- |
| macOS, host switch, UBSan, `-O0` and `-O2` | 11 cases each pass |
| negative path | a copy of the switch without the x27/x28 and d14/d15 restores fails the `host` case |
| macOS, `-DPS4_FIBER_UCONTEXT` | `success`, `host`, `returning` pass (fallback kept for other hosts) |
| iphoneos arm64 | the fixture compiles and links, no ucontext symbol; not executed |
| iOS simulator (`xcrun simctl spawn`), `-O0` and `-O2` | 11 cases each pass |

The iPhoneOS execution evidence is the game itself, not this fixture: see
`docs/decisions/0005-ios-port.md`.

Tests contain project-owned synthetic callbacks only, no game bytes. No full
translation, full build, or P3D launch was performed in this scoped task.

## Limits and next gate

Contextless fibers can be initialized but their execution fails explicitly;
Orbis uses restart/discard semantics on the calling thread's stack that this
continuation implementation does not yet model. Cross-thread migration of a
started continuation also fails explicitly. Unsupported internal flags abort.
These failures do not return apparent service success.

Guest range checks use `mem_size`; they cannot prove sparse VM page permissions
with the present runtime contract. Guest object internals are opaque: the native
continuation is not serialized into the guest `context` field. No teardown hook
has been added to core runtime: callers must Finalize fibers before releasing
their owning guest context or image. Guest-thread exit with live fibers needs
an explicit lifecycle integration. Signal-handler-driven switching, guest
exceptions spanning different fiber stacks, and host FP rounding-environment
interaction with translated operations have not been validated. A host stack
overflow hits a guard page and the fault handler then runs on the exhausted
stack, so the process dies without the runtime's diagnostic. ASan fiber
stack-switch hooks are not implemented; the tests use UBSan.

The supplied P3D boot context has a nonzero aligned 128 KiB stack, which matches
the supported execution path. P3D boots through its fiber-based job system with
this implementation on macOS and on an iPad Pro (M5). The review here is
**self-review**, not independent or firmware-oracle validation.
