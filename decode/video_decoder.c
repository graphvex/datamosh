#include "vex.h"
#include "decode/video_decoder_internal.h"
#include "nio/datamosh_memory.h"

#include <string.h>

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: VideoDecoder (datamosh/decode/video_decoder.c)
 * ============================================================================
 * Backend-agnostic video decoder driving pluggable VideoDecoderDriver seams
 * (Apple AVFoundation / VideoToolbox, optional FFmpeg, or native codecs) either
 * directly into zero-copy GraphicsBackingImage surfaces or into a standalone
 * MediaArena inside MediaPool. Includes a deterministic synthetic test-pattern
 * driver for zero-dependency headless verification.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: VideoDecoder (decode/video_decoder.c)
 * ============================================================================
 * Manages decoder lifecycle, CPU MediaArena decoding, zero-copy hardware
 * GraphicsBackingImage decoding, and timestamp seeking.
 *
 * --FIELDS-------------------------------
 * private  VideoDecoderDriver driver  owns backend context via destroyContext
 * private  VideoStreamInfo    info    cached container and stream metadata
 * private  u32                decodedCount monotonic decoded frame count
 *
 * --CONSTRUCTORS-------------------------
 * public   VideoDecoder_2(...)        wraps explicit VideoDecoderDriver vtable
 * public   VideoDecoder_synthetic     built-in RGBA8 synthetic pattern decoder
 *
 * --FUNCTIONS----------------------------
 * public   VideoDecoder_destroy       tears down driver context and frees self
 * public   VideoDecoder_supportsBacking true when driver supports zero-copy backing
 * public   VideoDecoder_readFrame     decodes next frame into MediaArena
 * public   VideoDecoder_readBacking   decodes next frame as GraphicsBackingImage
 * public   VideoDecoder_seekUs        seeks stream to target microseconds
 *
 * --GETTERS------------------------------
 * public   VideoDecoder_driverName    backend driver name
 * public   VideoDecoder_streamInfo    cached stream metadata
 * public   VideoDecoder_decodedCount  total decoded frames
 * ============================================================================
 */

;;GETTER
static VideoDecoderDriver VideoDecoder_driverField(const VideoDecoder *d)
{
    VideoDecoderDriver empty;
    memset(&empty, 0, sizeof(empty));
    if (!d)
        return empty;

    return (*d).driver;
}

;;SETTER
static fn VideoDecoder_setDriverField(VideoDecoder *d, VideoDecoderDriver v)
{
    if (!d)
        return;

    (*d).driver = v;
}

;;SETTER
static fn VideoDecoder_setInfoField(VideoDecoder *d, VideoStreamInfo v)
{
    if (!d)
        return;

    (*d).info = v;
}

;;SETTER
static fn VideoDecoder_setDecodedCountField(VideoDecoder *d, u32 c)
{
    if (!d)
        return;

    (*d).decodedCount = c;
}

;;GETTER
static u32 Synth_width(const SyntheticVideoState *s)
{
    if (!s)
        return 0u;

    return (*s).width;
}

;;GETTER
static u32 Synth_height(const SyntheticVideoState *s)
{
    if (!s)
        return 0u;

    return (*s).height;
}

;;GETTER
static u32 Synth_fps(const SyntheticVideoState *s)
{
    if (!s)
        return 30u;

    return (*s).fps;
}

;;GETTER
static u32 Synth_totalFrames(const SyntheticVideoState *s)
{
    if (!s)
        return 0u;

    return (*s).totalFrames;
}

;;GETTER
static u32 Synth_nextFrame(const SyntheticVideoState *s)
{
    if (!s)
        return 0u;

    return (*s).nextFrame;
}

;;SETTER
static fn Synth_setNextFrame(SyntheticVideoState *s, u32 idx)
{
    if (!s)
        return;

    (*s).nextFrame = idx;
}

;;SETTER
static fn Synth_setFields(SyntheticVideoState *s, u32 w, u32 h, u32 fps, u32 total)
{
    if (!s)
        return;

    (*s).width = w;
    (*s).height = h;
    (*s).fps = fps;
    (*s).totalFrames = total;
    (*s).nextFrame = 0u;
}

static bool synthReadFrame(any context, MediaArena *arena, MediaFrame *outFrame)
{
    SyntheticVideoState *s = (SyntheticVideoState*) context;
    if (!s || !arena || !outFrame)
        return false;

    u32 idx = Synth_nextFrame(s);
    if (idx >= Synth_totalFrames(s))
        return false;

    u32 w = Synth_width(s);
    u32 h = Synth_height(s);
    u32 fps = Synth_fps(s);
    u64 ptsUs = ((u64) idx * 1000000ULL) / (u64) (fps > 0u ? fps : 30u);
    MediaFrame frame = MediaArena_allocFrame(arena, w, h, MEDIA_PIXEL_RGBA8, ptsUs, idx);
    if (!MediaFrame_isValid(&frame))
        return false;

    u8 *px = frame.data;
    for (u32 y = 0u; y < h; y++) {
        u8 *row = px + (bytes) y * (bytes) frame.strideBytes;
        for (u32 x = 0u; x < w; x++) {
            row[x * 4u + 0u] = (u8) ((x + idx * 17u) & 0xFFu);
            row[x * 4u + 1u] = (u8) ((y + idx * 9u) & 0xFFu);
            row[x * 4u + 2u] = (u8) ((idx * 31u) & 0xFFu);
            row[x * 4u + 3u] = 255u;
        }
    }
    Synth_setNextFrame(s, idx + 1u);
    *outFrame = frame;
    return true;
}

static bool synthSeekUs(any context, u64 targetUs)
{
    SyntheticVideoState *s = (SyntheticVideoState*) context;
    if (!s)
        return false;

    u32 fps = Synth_fps(s);
    u64 idx = (targetUs * (u64) (fps > 0u ? fps : 30u)) / 1000000ULL;
    u32 total = Synth_totalFrames(s);
    if (idx >= (u64) total)
        idx = total > 0u ? (u64) (total - 1u) : 0u;

    Synth_setNextFrame(s, (u32) idx);
    return true;
}

static fn synthDestroy(any context)
{
    if (!context)
        return;

    MemoryArena_free(Datamosh_arena(), context);
}

;;GETTER
static bool VideoDecoderDriver_hasReadFrame(const VideoDecoderDriver *driver)
{
    if (!driver)
        return false;

    return (*driver).readFrame != nullptr;
}

;;CONSTRUCTOR
/**
 * Creates a VideoDecoder wrapping an explicit VideoDecoderDriver vtable.
 * @param driver backend driver vtable (must provide readFrame)
 * @param info   stream metadata
 * @return owned VideoDecoder pointer, or nullptr on failure
 */
VideoDecoder *VideoDecoder_2(const VideoDecoderDriver *driver, const VideoStreamInfo *info)
{
    if (!VideoDecoderDriver_hasReadFrame(driver))
        return nullptr;

    VideoDecoder *dec = (VideoDecoder*) MemoryArena_alloc(Datamosh_arena(), 0, sizeof(VideoDecoder));
    if (!dec)
        return nullptr;

    memset(dec, 0, sizeof(VideoDecoder));
    VideoDecoder_setDriverField(dec, *driver);
    if (info)
        VideoDecoder_setInfoField(dec, *info);

    VideoDecoder_setDecodedCountField(dec, 0u);
    return dec;
}

;;CONSTRUCTOR
/**
 * Creates a deterministic synthetic RGBA8 video decoder for zero-dependency
 * testing of the MediaPool and frame pipeline.
 * @param width      frame width in pixels
 * @param height     frame height in pixels
 * @param fps        frames per second
 * @param frameCount total frames in synthetic stream
 * @return owned VideoDecoder pointer, or nullptr on failure
 */
VideoDecoder *VideoDecoder_synthetic(u32 width, u32 height, u32 fps, u32 frameCount)
{
    if (width == 0u || height == 0u || frameCount == 0u)
        return nullptr;

    u32 safeFps = fps > 0u ? fps : 30u;
    SyntheticVideoState *state = (SyntheticVideoState*) MemoryArena_alloc(
        Datamosh_arena(), 0, sizeof(SyntheticVideoState));
    if (!state)
        return nullptr;

    Synth_setFields(state, width, height, safeFps, frameCount);

    VideoDecoderDriver drv;
    memset(&drv, 0, sizeof(drv));
    drv.name = "synthetic";
    drv.context = state;
    drv.readFrame = synthReadFrame;
    drv.seekUs = synthSeekUs;
    drv.destroyContext = synthDestroy;

    VideoStreamInfo info;
    memset(&info, 0, sizeof(info));
    info.codecName = "synthetic-rgba8";
    info.durationUs = ((u64) frameCount * 1000000ULL) / (u64) safeFps;
    info.width = width;
    info.height = height;
    info.fpsNum = safeFps;
    info.fpsDen = 1u;
    info.format = MEDIA_PIXEL_RGBA8;

    VideoDecoder *dec = VideoDecoder(&drv, &info);
    if (!dec)
        synthDestroy(state);

    return dec;
}

;;DECONSTRUCT
fn VideoDecoder_destroy(VideoDecoder *decoder)
{
    if (!decoder)
        return;

    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (drv.destroyContext)
        drv.destroyContext(drv.context);

    MemoryArena_free(Datamosh_arena(), decoder);
}

bool VideoDecoder_supportsBacking(const VideoDecoder *decoder)
{
    if (!decoder)
        return false;

    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    return drv.readBacking != nullptr;
}

bool VideoDecoder_readFrame(VideoDecoder *decoder, MediaArena *arena, MediaFrame *outFrame)
{
    if (!decoder || !arena || !outFrame)
        return false;

    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (!drv.readFrame || !drv.readFrame(drv.context, arena, outFrame))
        return false;

    VideoDecoder_setDecodedCountField(decoder, VideoDecoder_decodedCount(decoder) + 1u);
    return true;
}

bool VideoDecoder_readBacking(VideoDecoder *decoder, Graphics *g,
                              GraphicsBackingImage *outBacking,
                              u64 *outPtsUs, u32 *outFrameIndex)
{
    if (!decoder || !g || !outBacking)
        return false;

    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (!drv.readBacking)
        return false;

    if (!drv.readBacking(drv.context, g, outBacking, outPtsUs, outFrameIndex))
        return false;

    VideoDecoder_setDecodedCountField(decoder, VideoDecoder_decodedCount(decoder) + 1u);
    return true;
}

bool VideoDecoder_seekUs(VideoDecoder *decoder, u64 targetUs)
{
    if (!decoder)
        return false;

    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (!drv.seekUs)
        return false;

    return drv.seekUs(drv.context, targetUs);
}

;;GETTER
string VideoDecoder_driverName(const VideoDecoder *decoder)
{
    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    return drv.name ? drv.name : "unknown";
}

;;GETTER
VideoStreamInfo VideoDecoder_streamInfo(const VideoDecoder *decoder)
{
    VideoStreamInfo empty;
    memset(&empty, 0, sizeof(empty));
    if (!decoder)
        return empty;

    return (*decoder).info;
}

;;GETTER
u32 VideoDecoder_decodedCount(const VideoDecoder *decoder)
{
    if (!decoder)
        return 0u;

    return (*decoder).decodedCount;
}
