#ifndef DATAMOSH_AVF_DECODER_INTERNAL_H
#define DATAMOSH_AVF_DECODER_INTERNAL_H

/**
 * avf/avf_decoder_internal.h -- private opaque handle container for the
 * macOS AVFoundation VideoDecoderDriver implementation.
 */

#include "vex.h"
#include "avf/avf_decoder.h"

#define AVF_CODEC_NAME_CAP 32u

/**
 * Private state backing an AVFoundation VideoDecoder instance.
 *
 * any assetHandle              - retained AVURLAsset handle
 * any trackHandle              - retained first video AVAssetTrack handle
 * any readerHandle             - retained active AVAssetReader handle
 * any outputHandle             - retained AVAssetReaderTrackOutput handle
 * u32 width                    - natural coded video width in pixels
 * u32 height                   - natural coded video height in pixels
 * u32 fpsNum                   - nominal frame rate numerator
 * u32 fpsDen                   - nominal frame rate denominator
 * u64 durationUs               - stream duration in microseconds
 * u32 nextFrame                - monotonic decoded frame index
 * bool eof                     - true once reader reaches end of stream
 * utf8 codecName[]             - short NUL-terminated codec FourCC label
 */
typedef struct AvfDecoderState {
    any assetHandle;
    any trackHandle;
    any readerHandle;
    any outputHandle;
    u32 width;
    u32 height;
    u32 fpsNum;
    u32 fpsDen;
    u64 durationUs;
    u32 nextFrame;
    bool eof;
    utf8 codecName[AVF_CODEC_NAME_CAP];
} AvfDecoderState;

#endif
