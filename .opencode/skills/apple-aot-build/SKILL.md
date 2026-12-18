---
name: apple-aot-build
description: Build and inspect Persona Dancing native AOT slices for macOS ARM64, iOS simulator, and iPhoneOS ARM64 apps. Use for Apple build targets, Mach-O platform verification, genuine game-code linkage, signing separation, or execution acceptance.
---

# Apple AOT build

Read root `AGENTS.md`, `apps/AGENTS.md`, and `docs/dev/strategy.md`.

## Workflow

1. Establish which generated game slice/runtime/wrapper is being built and its
   executable hash. Inspect installed Xcode/SDK/compiler versions. Select minimum
   OS support based on APIs, not the currently installed SDK.
2. Use distinct build directories for macOS, simulator, and iPhoneOS. Share the
   actual translated C/runtime and keep each host thin. Store outputs locally.
3. Build/run macOS fixtures for rapid validation. Record compiler flags and all
   required sources; avoid silently pulling the complete reference runtime.
4. Build the simulator app and iPhoneOS app as separate targets/configurations.
   Document reproducible commands using the selected build system. Do not invent
   commands for a target that has not been created.
5. Ensure app code calls the stable wrapper and real translated symbols survive
   dead stripping. An empty shell or shim forwarding body does not satisfy MVP.
6. Inspect architecture, Mach-O platform/load commands, and relevant symbols/map
   using installed native tools such as `xcrun vtool`, `otool`, and `nm`.
   ARM64 architecture alone does not establish an iPhoneOS binary.
7. Keep unsigned compilation/linking, simulator execution, signed installation,
   and device execution separate. Use existing signing configuration deliberately;
   keep credentials/provisioning/user presets untracked.
8. Execute deterministic slice fixtures in the app when that stage is available;
   display/report identity, selected function ranges, inputs, and results.

## Acceptance and output

Provide a matrix of target/SDK/platform, compile/link result, real game symbols,
fixture execution, signing/install result, and semantic-check status. Explicitly
label stages not attempted. The MVP is genuine P3D code linked in iPhoneOS ARM64;
simulator execution is valuable but does not establish on-device execution.

Audit for native CPU code generation, executable guest mappings, or trampoline/JIT
fallback. Later Metal shader compilation is a separate GPU concern. For full-game
mobile work add memory pressure, lifecycle, audio/input timing, and device checks.
