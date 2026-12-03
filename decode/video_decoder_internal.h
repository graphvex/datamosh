#ifndef DATAMOSH_VIDEO_DECODER_INTERNAL_H
#define DATAMOSH_VIDEO_DECODER_INTERNAL_H

/**
 * decode/video_decoder_internal.h -- private decoder state structs for
 * decode/video_decoder.c.
 */

#include "decode/video_decoder.h"

/**
 * Internal VideoDecoder instance owning a backend VideoDecoderDriver vtable.
 *
 * VideoDecoderDriver driver - active backend driver vtable
 * VideoStreamInfo info      - cached container/codec stream metadata
 * u32 decodedCount          - monotonic count of decoded frames
 */
struct VideoDecoderData {
    VideoDecoderDriver driver;
    VideoStreamInfo info;
    u32 decodedCount;
};

/**
 * Internal state for the built-in deterministic synthetic video decoder.
 *
 * u32 width       - frame width in pixels
 * u32 height      - frame height in pixels
 * u32 fps         - nominal frame rate
 * u32 totalFrames - total frame count in synthetic clip
 * u32 nextFrame   - next frame index to emit
 */
typedef struct SyntheticVideoState {
    u32 width;
    u32 height;
    u32 fps;
    u32 totalFrames;
    u32 nextFrame;
} SyntheticVideoState;

#endif
