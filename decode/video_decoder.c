#include "vex.h"
#include "decode/video_decoder.h"
#include "nio/datamosh_memory.h"

#include <string.h>

struct VideoDecoder {
    VideoDecoderDriver driver;
    VideoStreamInfo info;
    u32 decodedCount;
};

struct SyntheticVideoState {
    u32 width;
    u32 height;
    u32 fps;
    u32 totalFrames;
    u32 nextFrame;
};

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: VideoDecoder (datamosh/decoder/video_decoder.c)
 * ============================================================================
 * Backend-agnostic video decoder driving pluggable VideoDecoderDriver seams
 * (VideoToolbox, optional FFmpeg, or native codecs) directly into a standalone
 * MediaArena inside MediaPool. Includes a deterministic synthetic test-pattern
 * driver for zero-dependency headless verification.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: VideoDecoder (decoder/video_decoder.c)
 * ============================================================================
 * Manages decoder lifecycle, frame decoding into MediaArena, and seeking.
 * ============================================================================
 */

;;GETTER
static VideoDecoderDriver VideoDecoder_driverField(const VideoDecoder *d) {
    VideoDecoderDriver empty;
    memset(&empty, 0, sizeof(empty));
    return d ? (*d).driver : empty;
}
;;SETTER
static fn VideoDecoder_setDriverField(VideoDecoder *d, VideoDecoderDriver v)
{
    if (d)
        (*d).driver = v;
}
;;SETTER
static fn VideoDecoder_setInfoField(VideoDecoder *d, VideoStreamInfo v)
{
    if (d)
        (*d).info = v;
}
;;SETTER
static fn VideoDecoder_setDecodedCountField(VideoDecoder *d, u32 c)
{
    if (d)
        (*d).decodedCount = c;
}

;;GETTER
static u32 Synth_width(const struct SyntheticVideoState *s)
{
    return s ? (*s).width : 0u;
}
;;GETTER
static u32 Synth_height(const struct SyntheticVideoState *s)
{
    return s ? (*s).height : 0u;
}
;;GETTER
static u32 Synth_fps(const struct SyntheticVideoState *s)
{
    return s ? (*s).fps : 30u;
}
;;GETTER
static u32 Synth_totalFrames(const struct SyntheticVideoState *s)
{
    return s ? (*s).totalFrames : 0u;
}
;;GETTER
static u32 Synth_nextFrame(const struct SyntheticVideoState *s)
{
    return s ? (*s).nextFrame : 0u;
}
;;SETTER
static fn Synth_setNextFrame(struct SyntheticVideoState *s, u32 idx)
{
    if (s)
        (*s).nextFrame = idx;
}
;;SETTER
static fn Synth_setFields(struct SyntheticVideoState *s, u32 w, u32 h, u32 fps, u32 total) {
    if (!s)
        return;
    (*s).width = w;
    (*s).height = h;
    (*s).fps = fps;
    (*s).totalFrames = total;
    (*s).nextFrame = 0u;
}

static bool synthReadFrame(any context, MediaArena *arena, MediaFrame *outFrame) {
    struct SyntheticVideoState *s = (struct SyntheticVideoState*) context;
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

static bool synthSeekUs(any context, u64 targetUs) {
    struct SyntheticVideoState *s = (struct SyntheticVideoState*) context;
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

static fn synthDestroy(any context) {
    if (context)
        MemoryArena_free(Datamosh_arena(), context);
}

;;GETTER
static bool VideoDecoderDriver_hasReadFrame(const VideoDecoderDriver *driver)
{
    return driver != nullptr && (*driver).readFrame != nullptr;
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
    struct SyntheticVideoState *state = (struct SyntheticVideoState*) MemoryArena_alloc(
        Datamosh_arena(), 0, sizeof(struct SyntheticVideoState));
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
fn VideoDecoder_destroy(VideoDecoder *decoder) {
    if (!decoder)
        return;
    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (drv.destroyContext)
        drv.destroyContext(drv.context);
    MemoryArena_free(Datamosh_arena(), decoder);
}

bool VideoDecoder_readFrame(VideoDecoder *decoder, MediaArena *arena, MediaFrame *outFrame) {
    if (!decoder || !arena || !outFrame)
        return false;
    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (!drv.readFrame || !drv.readFrame(drv.context, arena, outFrame))
        return false;
    VideoDecoder_setDecodedCountField(decoder, VideoDecoder_decodedCount(decoder) + 1u);
    return true;
}

bool VideoDecoder_seekUs(VideoDecoder *decoder, u64 targetUs) {
    if (!decoder)
        return false;
    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    if (!drv.seekUs)
        return false;
    return drv.seekUs(drv.context, targetUs);
}

;;GETTER
string VideoDecoder_driverName(const VideoDecoder *decoder) {
    VideoDecoderDriver drv = VideoDecoder_driverField(decoder);
    return drv.name ? drv.name : "unknown";
}

;;GETTER
VideoStreamInfo VideoDecoder_streamInfo(const VideoDecoder *decoder) {
    VideoStreamInfo empty;
    memset(&empty, 0, sizeof(empty));
    return decoder ? (*decoder).info : empty;
}

;;GETTER
u32 VideoDecoder_decodedCount(const VideoDecoder *decoder)
{
    return decoder ? (*decoder).decodedCount : 0u;
}
