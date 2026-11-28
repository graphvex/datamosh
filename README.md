# datamosh

Standalone video decoding, media frame pool, and frame-processing engine for
the `graphvex` stack.

```bash
# Build and run the headless datamosh test suite from worktree/
clang -std=gnu23 -g -O2 -Wall -Wextra -Werror -DVEX_PLATFORM_APPLE \
  -I"vex" -I"lib" -I"vex/re" -I"vex/graphvex/datamosh" \
  vex/re/nio/mem.c vex/re/nio/arena.c vex/re/nio/pool.c vex/re/nio/transient.c \
  vex/re/atomic/spin_lock.c vex/re/struct/ring.c \
  vex/graphvex/datamosh/nio/datamosh_memory.c \
  vex/graphvex/datamosh/pool/media_pool.c \
  vex/graphvex/datamosh/decoder/video_decoder.c \
  vex/graphvex/datamosh/tests/datamosh_test.c \
  -o /tmp/datamosh_test && /tmp/datamosh_test
```

## Problem and Purpose

Video frames (4K RGBA8 / NV12 / YUV420P) are large and bursty. Putting them
inside `re`'s shared CPU `MemoryPool` or `graphvex`'s `ImagePool` lets a
single runaway stream starve or corrupt unrelated arenas. `datamosh` owns its
own standalone `PROT_NONE`-guarded `MediaPool` / `MediaArena` for software,
synthetic, and scrub-cache frames while outputting live hardware video frames
directly as zero-copy `GraphicsBackingImage` surfaces (`IOSurface` on macOS
through `graphvex/api`, zero Metal/Vulkan hooks in `datamosh`).

## Architecture and Seams

- **`nio/media_pool.{h,c}`** -- Standalone `MediaPool` and `MediaArena`
  backed by OS mappings bracketed by leading and trailing `PROT_NONE` guard
  pages, zero-on-alloc, volatile zero-on-free, and 32-byte alignment floor.
- **`decode/video_decoder.{h,c}`** -- Opaque `VideoDecoder` and
  `VideoDecoderDriver` vtable seam (`readFrame`, optional zero-copy
  `readBacking`, `seekUs`, `destroyContext`), plus a built-in
  `VideoDecoder_synthetic` test-pattern driver for headless verification.
- **`stream/video_stream.{h,c}`** -- Dedicated per-video background decode,
  real-time playback pacing, and coalesced fast-forward scrub thread emitting
  universal `Image` currency (`GraphicsBackingImage` zero-copy on hardware
  drivers, or `MediaPool` + `ImageArena` fallback).
- **`avf/avf_decoder_cocoa.m`** -- Native macOS AVFoundation / CoreVideo
  hardware decoder outputting `IOSurface`-backed NV12 frames zero-copy as
  `GraphicsBackingImage` (and CPU NV12 into `MediaArena` as fallback).
- **`nio/datamosh_memory.{h,c}`** -- Lazy `Datamosh_arena()`,
  `Datamosh_mediaPool()`, `Datamosh_mediaArena()`, and `Datamosh_shutdown()`.
- **Backend driver roadmap (same `VideoDecoderDriver` seam):**
  - `videotoolbox/` (macOS native hardware H.264 / HEVC / ProRes / AV1 via
    Apple VideoToolbox + AVFoundation, zero external dependencies).
  - `ffmpeg/` (optional `libavcodec`/`libavformat` driver for MKV, WebM, VP9,
    and wide container coverage; `AV*` tokens stay strictly inside `ffmpeg/`).
  - `native/` (future pure-C23 demuxer/decoder for zero-dependency portable
    playback).

## Scope and Limitations

- **Scope:** Standalone media frame pool, video decode driver seam, and
  frame-level video processing/effects.
- **Deliberately not covered:** No UI widgets or window presentation (belongs
  to `collage` and `darling`), no audio device output (belongs to `samplerate`),
  and no vendor codec headers (`AVFormatContext`, `VTDecompressionSessionRef`)
  in any public header.
- **Current status:** `MediaPool`, `MediaArena`, `VideoDecoder`, and
  `VideoDecoder_synthetic` are implemented and tested on macOS arm64. Real
  VideoToolbox and FFmpeg drivers are planned next.
