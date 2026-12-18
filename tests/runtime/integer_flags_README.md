# Full-runtime integer flags verification

Run from the repository root:

```sh
python3 tests/runtime/integer_flags_test.py
```

Uses installed Go, Clang, ARM64 execution, and x86_64 execution under Rosetta.
Go commands set `GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off` and `-mod=vendor`.
Outputs stay under ignored `local/p3d/boot/integer-flags/`. The fixture is
project-owned synthetic code; no game executable or game bytes are inputs.
The oracle is development-only and is not included in shipped app targets.

## Scope and contracts

- `runtime/boot/integer-flags.patch` overlays original PS4Recomp revision
  `63510f6384ba362af89491900f631172483b5eea`, with GPL-2.0-or-later retained.
  The runner checks application to disposable original files and exact equality
  with the local runtime header and `alu.go`, plus the generated header mirror.
- ADD/SUB/ADC/SBB define CF/PF/AF/ZF/SF/OF. ADC/SBB use original operands for
  OF/AF and explicit incoming carry; comparisons account for full-width carry
  and borrow without overflowing C signed arithmetic or truncating `b + CF`.
- AND/OR/XOR define CF/PF/ZF/SF/OF. AF is undefined: the helpers retain it,
  tests check retention, and original-instruction comparisons mask it out.
- INC/DEC define PF/AF/ZF/SF/OF and preserve CF. Tests include both incoming
  CF values. DF and unrelated sentinel state remain unchanged.

## Verification evidence (2026-10-10, self-review)

**Passed: 1,474,134 cases**, each comparing an independent wide-arithmetic
model with original AMD64 instructions and native ARM64 helper execution.
Actual lifter-generated register-operation C is compiled and executed alongside
the ARM64 helpers; flags, results, partial-register preservation, 32-bit
zero-extension, source-register preservation, and sentinel state are checked.
This is execution verification, not an emitted-string assertion.

- Eight-bit ADD/SUB/ADC/SBB/AND/OR/XOR: every operand pair with incoming CF
  zero and one (917,504 cases, including 524,288 arithmetic cases).
- Eight-bit INC/DEC: every operand with incoming CF zero and one (1,024 cases).
- Each of 16/32/64 bits: nine operations, both CF inputs, 17-by-17 boundary
  pairs and 10,000 deterministic random pairs (185,202 cases per width).
- ARM64 build: `-O2 -Wall -Wextra -Werror -fsanitize=undefined
  -fno-sanitize-recover=all`; no sanitizer diagnostics.
- Original-instruction oracle: Clang x86_64 inline assembly, `BT` to establish
  input CF and `PUSHFQ` immediately after the operation to capture output flags;
  `-mno-red-zone` protects compiler temporaries from the push.
- Focused local `go test -mod=vendor ./pkg/lifter` and `go vet` of the lifter
  package and emission driver passed without downloading dependencies.
- Result/defined-flags stream SHA-256:
  `730a892fdf3bfdb7edc4433d89c14b21ab81054e19709b5bcaf4958aee93aeb4`.

## Limits and integration

The instruction oracle runs under Rosetta, rather than physical x86_64
hardware. Wide operands are representative, not exhaustive. Executed emitted
fixtures cover register operands; memory/immediate addressing and flag-liveness
analysis are outside this verification. Shift/rotate/multiply flags remain
outside this fix even where upstream reuses a logical flag setter.

Existing full-game generated ADC/SBB bodies must be regenerated or corrected by
their owner: the header update cannot change old helper calls or restore a
previously truncated SBB operand. No full rebuild, game launch, boot, or gameplay
result is established by this focused test.
