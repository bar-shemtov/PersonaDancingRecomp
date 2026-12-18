# 0003: Execute P3D GCN work as Metal compute over guest memory

Status: accepted for the first rendering milestone (2026-10-10). Self decision,
not an independent review.

## Context

Attempt 26 (`generated/p3d/boot-debug-5`, typed draw capture) recorded the first
64 draws of the P3D boot frames:

- 16 distinct VS/PS programs (about 55 distinct GCN opcodes in total: VALU float
  math, `v_interp_p1/p2`, `image_sample*`, `image_load_mip`, SMRD, `exp`, exec
  masking with `s_and_saveexec_b64`/`s_cbranch_execz`, `s_swappc_b64` to a fetch
  shader). No GS/ES/HS/LS stages.
- Primitive types RECTLIST (0x11, `DrawIndexAuto` of 3), TRILIST and TRISTRIP.
- All color targets are tiled (`CB_COLOR*_ATTRIB` tile-mode index 10), formats
  2_10_10_10, 10_11_11 and 8_8_8_8, at 3840x2160 and smaller pyramids.
- The two VideoOut scanout buffers (`0x1000410000`, `0x1002400000`) are the 8_8_8_8
  targets of the final pass. VideoOut `tilingMode=0` is Sony's TILE mode, so the
  scanout is tiled. The earlier "linear scanout" assumption was wrong.
- Descriptors and constants live both in direct memory (`0x10_xxxx_xxxx`) and low
  guest memory (for example V# bases near `0x17a3000`).

On the M1 Pro used here, `MTLDevice.maxBufferLength` is 8 GiB, and
`newBufferWithBytesNoCopy` wraps an 8 GiB window of the 512 GiB guest mapping.
However, kernels bound to two 8 GiB windows were silently not executed: the
command buffers reported completion and nothing ran (attempts 27-50). 4 and
5 GiB windows run; 6 GiB fails with an out-of-memory callback. Windows are
therefore 4 GiB, and every kernel counts its entries so a skipped launch fails
closed.

## Decision

Guest memory stays the only authoritative copy of every GPU resource. The runtime
translates each reached GCN program (compute, VS with its fetch shader, PS) to
Metal Shading Language and runs it as compute kernels that read and write guest
memory through no-copy buffer windows:

1. Two windows: guest `[0, 4 GiB)` and `[0x10_0000_0000, +4 GiB)`. A guest
   address outside both windows is a reported, fail-closed error.
2. Compute dispatch: one Metal thread per GCN lane. Scalar state is computed
   redundantly per thread; EXEC is a per-thread bit; branches use a basic-block
   state machine (`switch` in a loop) so arbitrary GCN control flow is preserved.
   Whole-wave operations are rejected until they are implemented.
3. Draws: the VS runs as a compute kernel per vertex into a scratch buffer of
   positions and parameters; a raster kernel covers each primitive (RECTLIST,
   TRILIST, TRISTRIP first), interpolates PS inputs per `SPI_PS_INPUT_CNTL_*`,
   runs the translated PS, packs the export per `SPI_SHADER_COL_FORMAT` and the CB
   format, blends per `CB_BLEND0_CONTROL`, and stores through the tile-mode
   address function into guest memory. Depth comes later, when a reached draw
   needs it.
4. Textures: `image_*` decode the T#/S# from guest memory and sample in the
   kernel with the same tiling and format decoders.
5. VideoOut presents by detiling the scanout buffer from guest memory.
6. Every unsupported opcode, encoding, format, tile mode, primitive type or state
   combination reached at runtime fails closed with the program address and
   instruction. A draw is no longer reported as rendered unless it ran.

Descriptor bases use the PS4 widths (V# base 40 bits, T# base 38 bits in
256-byte units, per shadPS4 `resource.h`); upper descriptor bits are not part
of the address.

Shader translation happens at runtime because programs are found in guest memory.
This is GPU code generation for Metal, not guest CPU code generation; guest CPU
code remains ahead-of-time native ARM64.

## Consequences

- No texture aliasing or CPU/GPU copy coherency is needed. CPU reads of render
  targets see GPU results once the submission completes.
- The software raster path is slower than Metal fixed-function raster. It is
  acceptable for the boot and menu frames; 3D dance scenes need measurement.
- Tiling, format conversion and GCN semantics must be validated against
  independent expectations (reference detiler as a development-only oracle,
  hand-derived instruction results), not only Metal compile success.
- The coverage-triangle painter is removed when the first real pass runs.
