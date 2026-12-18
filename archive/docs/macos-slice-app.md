# Running macOS slice app

The milestone is a launchable macOS ARM64 app that executes the already validated
P3D function `0x7790` and shows the fixture report. It is not an iPhoneOS build
or a game boot.

```sh
python3 tools/build_macos_slice_app.py \
  --generated generated/p3d/m2/slice \
  --app build/macos/P3DSlice.app \
  --launch
```

The script compiles the shared generated C and guest wrapper into
`P3DSlice.app`, checks the Mach-O platform and retained `_fn_0x7790` symbol,
ad-hoc signs the bundle for local launch, and runs four fixtures. `--launch`
opens the app; the window stays up with the report. Quit it from the Dock or
with `kill` when finished. No signing identity or credentials are stored.

Observed launch on 2026-10-10: process
`build/macos/P3DSlice.app/Contents/MacOS/P3DSlice`, platform `MACOS`, arch
`arm64`, four fixtures passed, including zero, low-bit, and high-bit inputs.
