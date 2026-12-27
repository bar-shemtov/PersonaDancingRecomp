# Pipeline cache

The renderer translates each of the game's shaders and builds a Metal or Vulkan pipeline for it when the
game first draws with it. Metal keeps its compiled code between runs, but the first compilation is slow,
and the system can drop that code, for example after an update. The game stood still for that time: in FEVER
TIME, for example, several new effects appear at once.

The renderer therefore writes down every shader and pipeline it meets. At the next start it builds them all
on other threads while the game shows its first screens.

Measured on the development Mac (P3D, start and the first minute of song 101, 71 pipelines, Metal's
own cache empty):

| | Without the file | With it |
| --- | --- | --- |
| Time that draws waited for pipelines | 10.9 s | 0 ms |
| Longest second in the song | 740 ms of waiting | 0 ms |
| All pipelines ready after | – | 3.5 s (0.1 s when Metal still has them) |

An effect that no earlier run has shown is still compiled when it appears, once.

## The file

`pipelines.bin` is next to the game's `config.toml`; on iOS it is in `ps4gpu-user/` in the app's folder.
`PS4_PIPELINE_CACHE=<file>` chooses another one and `PS4_PIPELINE_CACHE=off` turns it off. It is safe to
delete. It holds translated game shaders, so it is game-derived: never commit or distribute it.

- **Format** (`runtime/gpu/shim/video_core/pipeline_store.*`): a magic number, an identity, then records
  that are only ever appended, each with a hash. A cut-off or damaged end costs the records from there on.
  A lock lets one run write; a second one at the same time only reads.
- **Identity**: a hash of the recompiler's and pipeline sources (`runtime/gpu/cache_id.cmake`) and the sizes
  of the stored structures. A build with other sources starts the file again. The first record is the
  recompiler's device profile, and the file is also started again when that differs.
- **Records**: a shader permutation with its SPIR-V, or a pipeline's key and creation data. A permutation is
  known by its number, the order in which a run met it, so all of them are read before any pipeline and
  two files cannot be merged.
- **Not stored**: shaders of geometry and tessellation stages, because their state refers to guest memory.

## Building ahead

`PipelineCache::WarmUp` (`vk_pipeline_serialization.cpp` in the shadPS4 patch) reads the file and starts up
to four threads with a low priority. They go through the pipelines in the order in which they were first
used. A draw that needs a pipeline which is not ready builds it itself, or waits if a thread is
already at it. The threads read copies of the shader descriptions, because draws change the shared
ones. A host pause (`ps4gpu_pause`) stops them too.

The log says what happened:

```text
[ps4gpu] pipeline cache: 71 pipelines of 87 shaders read in 3 ms
[ps4gpu] pipeline cache: ready after 3.5 s (71 built ahead, 0 by the draw that needed it)
```

`PS4GPU_PIPELINE_TIMES=1` prints a line for everything a draw waited for: `[pipe] <ms since the first>
<g graphics, c compute, s shader> <ms>`. A shader's line is also part of the pipeline's wait.

To measure with an empty Metal cache, run a copy of the build inside an `.app` folder whose
`Info.plist` has a new `CFBundleIdentifier`: Metal keeps one cache per identifier.

## On the iPhone from the first song on

A pipeline file from a Mac fits an iPhone build of the same sources when both have the same device profile.
The Mac app's iPhone/iPad build puts the Mac's `pipelines.bin` into the app, and
`tools/ios_build.py --pipelines FILE` does the same. The app copies it when it knows more pipelines
than the device's own file (`PS4_PIPELINE_CACHE_SEED`).

## Tests

- `build/ps4gpu/cmake/pipeline_store_test`: records across runs, another identity, damaged and cut-off files,
  two runs at once, the supplied file. No GPU or game files.
- In the game: play a song twice with the same `PS4_PIPELINE_CACHE` file. The second log must have no
  `[pipe]` line above 1 ms, and the pictures must be the same.
