# Strict graphics submission boundary

This is a bounded fail-closed overlay, not a GCN frontend or working renderer.
Self-review only. Original reference checkouts are read-only.

## Source and overlay

The project keeps a single overlay, `runtime/boot/p3d-boot.patch`, which reproduces
all local PS4Recomp changes (including the libSceGnmDriver sources) against ORIGINAL
PS4Recomp `63510f6384ba362af89491900f631172483b5eea`, under GPL-2.0-or-later.
It contains runtime source only, no translated game CPU bodies or game bytes.
The test verifies that it applies with `git apply --check` to a pristine export of
that revision, and that applying it reproduces the libSceGnmDriver files in
`local/ps4recomp-full`. If the local copy is ahead of the committed overlay, the test
prints a WARNING naming the files and still tests the local sources.

The active backend is strict by construction, without an environment opt-out.
The old Metal prototype is retained under an unconditional `#if 0` for patch
review context; its shaders, Metal command submission and permissive parser are
never compiled. No replacement vertex/fragment/compute shader can succeed.

Supported semantics are limited to canonical type-2 padding, zero-filled NOP
padding, and validated uncolored push/set/pop debug marker layouts emitted by
the driver. Colored markers, flip-patch NOP tags and unfamiliar NOP layouts fail.
All register writes, clear-state, waits, events, writes, indirect buffers,
draws, dispatches and unknown operations fail explicitly. No register write is
discarded as if implemented. This intentionally can stop at startup state setup
before a shader/draw is reached.

Backend failure is latched for the process lifetime. Submit and submit-and-flip
consume the backend result and abort the host on failure, so a guest cannot
ignore an error and continue as if rendering worked. Submit-and-flip also aborts
after an inert-only submission: there is no implemented rendered surface to
present. Compute wait-semaphore and standalone GNM flip requests abort instead
of their previous no-op success. SubmitDone counts no
rendered frames; it returns success only for an inert boundary with no GPU work.

## First submission capture

Before rebuilding/running, the host may set:

```text
PS4_GRAPHICS_CAPTURE_DIR=/absolute/path/to/existing/ignored/local/p3d/boot/capture-unique-run
```

The caller creates a fresh existing directory under an ignored path. The runtime
does not create directories or infer repository paths. Game-derived output must
remain ignored. No capture is written without this explicit variable.

For the first nonempty, fully readable submission, output is:

- `first-submission.txt`: format/policy, RIP, count, per-stream guest VAs and
  sizes, configured limits, completion status, and `rendered=false`.
- `first-dcb-NNN.bin` / `first-ccb-NNN.bin`: exact immutable command snapshots.

These are captured before semantic rejection, including the other buffers in
the batch even if the first command fails. A complete bounded snapshot requires
all input spans to pass validation. An invalid/unreadable span fails with a
diagnostic; no complete capture is claimed in that case.

Limits: 64 DCB entries and corresponding CCB entries, `0x3ffffc` bytes per
nonempty buffer, 16 MiB total command bytes. Sizes and addresses are dword-aligned;
an absent CCB entry is exactly address=0/size=0. Descriptor and payload reads use
Mach checked copies, including protection/unreadable failures, rather than
unchecked dereferences. Guest descriptor and submit stack spans are also bounded.

Capture files use mode 0600 and exclusive creation; final directory/file symlinks
are rejected. Existing evidence causes a fatal capture failure, not overwrite.
Partial I/O output is possible; trust only `capture_complete=true`. No shader,
texture/resource dump, executable hash or guest-thread synchronization snapshot
is collected. The host must retain executable/profile identity and stderr beside
the capture; stderr supplies the failing opcode/header/buffer/offset/RIP.
Concurrent guest writes can race snapshots: this is bounded first-submission
evidence, not a proven atomic GPU/resource replay capture.

## Compute queue registration and producer boundary

Trial `local/p3d/boot/attempt-2/launch.log:59` stopped at MapComputeQueue after
resource/update/render workers started. That is registration, not shader execution.
This revision implements a bounded registration registry.

Read-only ABI evidence at shadPS4
`c9018ee9635ee631520c96188c98660c78c1ee53`:

- `src/core/libraries/gnmdriver/gnmdriver.cpp:1201–1244`: map validates pipe,
  queue, ring alignment/power-of-two size and read-pointer alignment, inserts a
  vqueue, initializes its guest read pointer to zero and returns index+1.
  The priority variant ignores priority.
- Same file `293–364`: DingDong uses the previous producer offset, explicit
  vqid=0 no-op, tail/head wrap splitting, and next=0 as the end of the ring.
- Same file `2400–2402`: Unmap takes **one vqid**, not pipe/queue IDs.
- `src/video_core/amdgpu/liverpool.h:36–38,133–142`: 7 usable pipes, 8 queue IDs
  per pipe, 64 vqueue registry slots.
- `src/video_core/amdgpu/liverpool.cpp:898–915,1132–1133`: read pointers advance
  on packet consumption, modulo ring size; ring units are dwords.
- `src/core/libraries/gnmdriver/gnm_error.h:54–60`: returned error identities.

Registry records retain process owner, registering thread, pipe/queue, ring and
read-pointer guest addresses, dword size, raw requested priority and producer/
consumer offsets. Invalid registration returns the corresponding negative ABI
error. No priority-range rule or scheduling behavior is invented: the pinned
reference ignores it; we retain its raw value for evidence only. IDs are 1..64;
unmap invalidates a record and makes its slot reusable; runtime destruction
clears records. Multiple registrations of the same pipe/queue are not rejected,
matching the reference's independently allocated vqueue records.

Defensive registration bounds additionally reject zero/unreadable ring addresses,
nonwritable/out-of-range read pointers and rings above 1,048,576 dwords (4 MiB).
Map uses guest addresses directly in the shims and writes the initial zero only
after validation and slot availability. This is a registration write, not a
fabricated GPU completion. Original PS4Recomp's two-argument Unmap C declaration
is left in its out-of-scope header; the shim implements the pinned one-vqid guest
ABI and ignores the original second native parameter.

DingDong requires a live same-process record, bounded producer offset and the
expected guest consumer pointer. It snapshots the registered ring, joins the
actual tail/head delta for strict parsing (including packets split across a
wrap), and accepts only already-supported inert operations. Only successful
inert consumption advances the read pointer, with an explicit no-GPU-work log.
Unsupported packets/GCN abort before changing the producer/consumer/read pointer.
Partial packets that extend beyond the available producer delta remain rejected;
cross-call partial-packet buffering is not implemented. Next offsets at ring size
are accepted as the reference's end endpoint; read pointers remain modulo size.

With `PS4_GRAPHICS_CAPTURE_DIR`, each nonempty producer change captures:

- `compute-qNNN-SSSSSS-ring.bin`: entire registered ring snapshot.
- `compute-qNNN-SSSSSS.txt`: vqid, pipe/queue, priority, read pointer, previous/new
  producer, consumer, tail/head spans, registering/submitting threads, workload,
  RIP/import, `rendered=false`, and `read_pointer_advanced=false` at capture time.

These captures precede semantic parsing; subsequent stderr says whether inert
consumption succeeded or execution was rejected. Indirect command targets and
shader/resource bytes are not followed/dumped. Capture file rules are the same
as first DCB/CCB capture. Explicit thread-local wrapper context association
preserves the reached guest RIP/import on void DingDong/unsupported wait/flip
failures without any core runtime changes. Direct native calls without a bound
context cannot establish guest identity and are not a substitute guest ABI.

## Checks

From the repository root:

```sh
python3 tests/runtime/graphics_test.py
```

The test verifies the overlay against a pristine export of the pinned reference,
runs ARM64 C/ObjC++ syntax checks of the local runtime sources, and builds only a
tiny production-driver/backend fixture with UBSan and dead stripping. Compile flags
and frameworks come from the highest-numbered `generated/p3d/boot-debug-N/build.ninja`
that exists; the sources compiled are the local `local/ps4recomp-full/pkg` tree.
No full CPU rebuild, game launch, generated CPU C compilation or dependency
download occurs. Fixture output and the temporary pristine export stay under
ignored `local/p3d/boot/graphics-fixture/`; tracked inputs are synthetic PM4 only.

Fixtures check inert packets/real driver marker emission, draw/compute rejection,
unknown opcode/register rejection, DCB/CCB truncation, packet type/header flags,
flip-patch NOP rejection, invalid sizes/count/aggregate, overflow/alignment,
PROT_NONE/unreadable descriptors, failure latching, stack/descriptor span errors,
and abort before flip/frame-count advancement. Queue fixtures cover returned ABI
errors, memory protections, 64-slot exhaustion, destruction, ID reuse, correct
one-vqid Unmap, raw priority preservation, process ownership across workers,
producer tail/head wrap and endpoints, corrupt consumer pointers, and unsupported
dispatch with unchanged consumer/read pointer, including a wrapped dispatch.
Capture tests check exact DCB/CCB bytes, capture-before-draw-rejection, actual queue
wrapper RIP/import, ring/wrap metadata, and refusal to overwrite evidence.

VideoOut and other runtime services are outside this overlay. Their independent
direct presentation/status behavior is not repaired or validated here. Remaining
GNM resource/event/status helper semantics are not a complete Orbis HLE audit.
Actual P3D first-submission reachability/capture and full launch/rendering await
the main agent's rebuild/run. Passing these fixtures proves rejection/evidence
contracts only, not graphics compatibility or a running game.
