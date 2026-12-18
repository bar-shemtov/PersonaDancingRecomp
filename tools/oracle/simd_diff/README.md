# SIMD/x87 differential oracle

Development-only. Compares the translator's lifted C for single instructions
against the original x86_64 instructions executed under Rosetta 2. Nothing here
is linked into the app.

```sh
# Game-derived case lists (ignored outputs): every vector/x87 form, register
# aliasing pattern and immediate reachable in the executable.
build/simd_diff inventory -elf local/p3d/intake-1/elf-v4/eboot.elf \
    -app-dir local/p3d/intake-1/extracted/CUSA12636 \
    -out local/p3d/simd-diff/inventory -priority 0x305000-0x30b000
# Differential run (builds the tool first; outputs stay under local/).
python3 tools/oracle/simd_diff/simd_diff.py \
    --cases tools/oracle/simd_diff/cases_synthetic.txt \
    --cases local/p3d/simd-diff/inventory/cases-p3d.txt --out local/p3d/simd-diff/run-N
```

Build `build/simd_diff` from `local/ps4recomp-full` with
`GOTOOLCHAIN=local GOPROXY=off GOSUMDB=off GOWORK=off go build -mod=vendor
-o ../../build/simd_diff ../../tools/oracle/simd_diff/simd_diff.go`.

## Design

- Each case line (Intel syntax) becomes a stub `insn; jmp _simd_case_exit`,
  assembled by clang. `simd_diff emit` decodes the stub bytes with the
  translator's x86asm decoder and lifts them with the real `pkg/lifter`
  (`LiftInstruction`), so decoding and lifting are both under test.
- `runner.c` is built twice. The x86_64 build (run with `arch -x86_64`) loads
  all 16 GPRs, RFLAGS status bits, all 16 YMM registers, MXCSR, an x87 stack and
  a 256-byte memory window through `x86_trampoline.S`, runs the original
  instruction and records the full state. The arm64 build (game flags `-O0
  -fno-strict-aliasing -ffp-contract=off`, linked with the real core runtime
  for out-of-line helpers) regenerates the identical inputs, runs the lifted C
  and compares everything: GPRs, CF/PF/AF/ZF/SF/DF/OF, YMM (including upper
  halves), MXCSR (sticky exception bits excluded), x87 depth and values, memory.
- Inputs per case (default 6000): all 65,536 byte pairs between odd/even
  registers, word/dword/float/double edge-value pairs, then lane-typed random
  data (saturation boundaries, small signed words, pixels, shift counts, float
  specials). Cases from the executable keep its aliasing patterns (for example
  `dst == src2`) and immediates, widened with all shift counts/predicates.
- Verdicts: PASS, FAIL (value mismatch), NAN-ONLY (only NaN sign/payload
  encodings differ), UNLIFTED (lifter rejects the form), X86-FAULT.

## Caveats

- Rosetta 2 is Apple's translator, not physical x86 hardware; a mismatch is
  treated as a lifter bug unless shown otherwise. Observed Rosetta deviations:
  PTEST/VPTEST keeps OF, SF, AF and PF at their input values instead of clearing them (Intel SDM clears them);
  vector registers and memory moved while a case-loaded MXCSR with DAZ/FTZ or
  non-default rounding is active were altered (the trampoline now restores
  MXCSR before saving state).
- RCPPS/RSQRTPS approximations are implementation-specific (Intel and AMD
  differ); the lifter computes exact values within the architectural bound.
- The x87 stack is modeled with doubles: expect subnormal double-rounding
  differences, single-step FPREM1 instead of partial remainders, and no sticky
  exception flags. x87 seeds avoid signaling NaNs and subnormals, which the
  trampoline's own FLD would alter before the case runs.
- Memory operands use `[r15+0x20]` only; RIP-relative and other addressing
  modes are covered by the decoder/lifter address path, not by this tool.

Remaining accepted FAILs (final-3, 15 forms; see the commit message): x87
FDIV/FDIVR(P) subnormal results differ by double rounding because the x87 stack
is modelled as doubles (needs an 80-bit stack); FPREM1 with exponent difference
>= 64 completes in one step where hardware reports a partial reduction (C2);
VPTEST flags (above); VRCPPS/VRSQRTPS are approximations within 1.5 * 2^-12,
which the oracle compares bit-exactly.
