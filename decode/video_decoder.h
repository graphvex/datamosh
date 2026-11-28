#ifndef DATAMOSH_VIDEO_DECODER_H
#define DATAMOSH_VIDEO_DECODER_H

/**
 * decode/video_decoder.h -- backend-agnostic video decoder seam.
 * Concrete drivers (Apple VideoToolbox, optional FFmpeg, or pure-C23 native
 * codecs) plug into VideoDecoderDriver without leaking vendor types here.
 */

#include "vex.h"
#include "nio/media_pool.h"
#include "core/graphics.h"

;;CLASSNAME("VideoStreamInfo")
/**
 * Container and codec stream metadata exposed after opening a media source.
 *
 * string codecName        - short human-readable codec name
 * u64 durationUs          - total duration in microseconds (0 if unknown)
 * u32 width               - coded frame width in pixels
 * u32 height              - coded frame height in pixels
 * u32 fpsNum              - frame rate numerator
 * u32 fpsDen              - frame rate denominator
 * MediaPixelFormat format - decoded pixel format
 * u32 _pad                - padding to 40 bytes
 */
typedef struct VideoStreamInfo {
    string codecName;
    u64 durationUs;
    u32 width;
    u32 height;
    u32 fpsNum;
    u32 fpsDen;
    MediaPixelFormat format;
    u32 _pad;
} VideoStreamInfo;

;;CLASSNAME("VideoDecoderDriver")
/**
 * Pluggable backend vtable for VideoDecoder.
 *
 * string name              - backend name ("videotoolbox", "ffmpeg", "synthetic")
 * any context              - opaque backend-owned decoder state
 * fn readFrame             - decodes next frame into MediaArena (CPU/software path)
 * fn readBacking           - optional zero-copy hardware GraphicsBackingImage decode
 * fn seekUs                - seeks stream to timestamp in microseconds
 * fn destroyContext        - tears down opaque backend state
 */
typedef struct VideoDecoderDriver {
    string name;
    any context;
    bool (*readFrame)(any context, MediaArena *arena, MediaFrame *outFrame);
    bool (*readBacking)(any context, Graphics *g, GraphicsBackingImage *outBacking,
                        u64 *outPtsUs, u32 *outFrameIndex);
    bool (*seekUs)(any context, u64 targetUs);
    fn (*destroyContext)(any context);
} VideoDecoderDriver;

typedef struct VideoDecoder VideoDecoder;

VideoDecoder *VideoDecoder_2(const VideoDecoderDriver *driver, const VideoStreamInfo *info);
#define VideoDecoder(...) CONSTRUCTOR_DISPATCH(VideoDecoder, __VA_ARGS__)

VideoDecoder *VideoDecoder_synthetic(u32 width, u32 height, u32 fps, u32 frameCount);

fn VideoDecoder_destroy(VideoDecoder *decoder);
bool VideoDecoder_supportsBacking(const VideoDecoder *decoder);
bool VideoDecoder_readFrame(VideoDecoder *decoder, MediaArena *arena, MediaFrame *outFrame);
bool VideoDecoder_readBacking(VideoDecoder *decoder, Graphics *g,
                              GraphicsBackingImage *outBacking,
                              u64 *outPtsUs, u32 *outFrameIndex);
bool VideoDecoder_seekUs(VideoDecoder *decoder, u64 targetUs);

;;GETTER
string VideoDecoder_driverName(const VideoDecoder *decoder);
;;GETTER
VideoStreamInfo VideoDecoder_streamInfo(const VideoDecoder *decoder);
;;GETTER
u32 VideoDecoder_decodedCount(const VideoDecoder *decoder);

#endif
