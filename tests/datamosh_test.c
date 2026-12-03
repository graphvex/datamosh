/**
 * Automated headless owner test for graphvex/datamosh.
 * Proves standalone guard-paged MediaPool/MediaArena isolation,
 * VideoDecoder_synthetic frame decode/seek, and VideoStream background
 * playback, coalesced fast-forward scrub, and universal Image currency handoff.
 */

#include "datamosh.h"
#include "graphvex.h"
#include "nio/graphvex_memory.h"

#include <assert.h>
#include <string.h>
#include <time.h>

static u32 s_mockBackingNextFrame = 0u;
static constexpr u32 MOCK_BACKING_TOTAL = 60u;

static bool mockBackingReadFrame(any context, MediaArena arena, MediaFrame *outFrame)
{
    (discard) context;
    if (!arena.pointer || arena.pointer == FREED || !outFrame || s_mockBackingNextFrame >= MOCK_BACKING_TOTAL)
        return false;

    u32 idx = s_mockBackingNextFrame++;
    u64 ptsUs = ((u64) idx * 1000000ULL) / 30ULL;
    MediaFrame frame = MediaArena_allocFrame(arena, 64u, 32u, MEDIA_PIXEL_NV12, ptsUs, idx);
    if (!MediaFrame_isValid(&frame))
        return false;

    *outFrame = frame;
    return true;
}

static bool mockBackingReadBacking(any context, Graphics g,
                                   GraphicsBackingImage *outBacking,
                                   u64 *outPtsUs, u32 *outFrameIndex)
{
    (discard) context;
    if (!g.pointer || g.pointer == FREED || !outBacking || s_mockBackingNextFrame >= MOCK_BACKING_TOTAL)
        return false;

    u32 idx = s_mockBackingNextFrame++;
    GraphicsBackingImage b = GraphicsBackingImage(g, 64u, 32u, PIXEL_FORMAT_NV12);
    if (!GraphicsBackingImage_isValid(&b))
        return false;

    *outBacking = b;
    if (outPtsUs)
        *outPtsUs = ((u64) idx * 1000000ULL) / 30ULL;

    if (outFrameIndex)
        *outFrameIndex = idx;

    return true;
}

static bool mockBackingSeekUs(any context, u64 targetUs)
{
    (discard) context;
    u64 idx = (targetUs * 30ULL) / 1000000ULL;
    if (idx >= MOCK_BACKING_TOTAL)
        idx = MOCK_BACKING_TOTAL - 1u;

    s_mockBackingNextFrame = (u32) idx;
    return true;
}

static fn testVideoStreamZeroCopyBacking()
{
    s_mockBackingNextFrame = 0u;
    ImagePool imgPool = ImagePool(4u * 1024u * 1024u);
    assert(imgPool.pointer != nullptr);
    Graphics g = Graphics(imgPool);
    assert(g.pointer != nullptr);

    VideoDecoderDriver drv;
    memset(&drv, 0, sizeof(drv));
    drv.name = "mock-iosurface-nv12";
    drv.readFrame = mockBackingReadFrame;
    drv.readBacking = mockBackingReadBacking;
    drv.seekUs = mockBackingSeekUs;

    VideoStreamInfo info;
    memset(&info, 0, sizeof(info));
    info.codecName = "mock-nv12";
    info.durationUs = 2000000ULL;
    info.width = 64u;
    info.height = 32u;
    info.fpsNum = 30u;
    info.fpsDen = 1u;
    info.format = MEDIA_PIXEL_NV12;

    VideoDecoder dec = VideoDecoder(&drv, &info);
    assert(dec.pointer != nullptr);
    assert(VideoDecoder_supportsBacking(dec));

    VideoStream stream = VideoStream();
    assert(stream.pointer != nullptr);
    ImageArena noArena = { 0u, nullptr };
    VideoStream_bindGraphics(stream, g, noArena);
    assert(VideoStream_openDecoder(stream, dec));

    if (Graphics_supportsDirectSurface(g)) {
        assert(VideoStream_isUsingBacking(stream));
        u64 seq0 = 0u;
        const Image *img0 = VideoStream_acquireImage(stream, &seq0);
        assert(img0 != nullptr);
        assert(Image_isBacking(img0));
        assert(Image_format(img0) == PIXEL_FORMAT_NV12);
        assert(Image_width(img0) == 64u && Image_height(img0) == 32u);

        assert(VideoStream_seekUs(stream, 300000ULL));
        for (u32 wait = 0u; wait < 40u; wait++) {
            if (VideoStream_frontSeq(stream) > seq0 && !VideoStream_hasPendingWork(stream))
                break;

            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 5000000LL;
            nanosleep(&ts, nullptr);
        }
        assert(VideoStream_fastForwardFrames(stream) > 0u);
        VideoStream_releaseImage(stream, img0);

        u64 seq1 = 0u;
        const Image *img1 = VideoStream_acquireImage(stream, &seq1);
        assert(img1 != nullptr);
        assert(Image_isBacking(img1));
        assert(seq1 > seq0);
        VideoStream_releaseImage(stream, img1);
    }

    VideoStream_destroy(&stream);
    Graphics_destroy(&g);
    ImagePool_destroy(&imgPool);
}

static fn sleepMs(u32 ms)
{
    struct timespec ts;
    ts.tv_sec = (timestamp) (ms / 1000u);
    ts.tv_nsec = (i64) (ms % 1000u) * 1000000LL;
    nanosleep(&ts, nullptr);
}

static fn testMediaPoolAndDecoder()
{
    MediaPool pool = MediaPool(4u * 1024u * 1024u);
    assert(pool.pointer != nullptr);
    assert(MediaPool_capacityBytes(pool) >= 4u * 1024u * 1024u);

    MediaArena arena = MediaArena(pool, 1024u * 1024u);
    assert(arena.pointer != nullptr);
    assert(MediaArena_capacityBytes(arena) == 1024u * 1024u);

    VideoDecoder dec = VideoDecoder_synthetic(64u, 32u, 60u, 10u);
    assert(dec.pointer != nullptr);
    assert(!VideoDecoder_supportsBacking(dec));
    VideoStreamInfo info = VideoDecoder_streamInfo(dec);
    assert(info.width == 64u && info.height == 32u && info.fpsNum == 60u);

    MediaFrame f0;
    assert(VideoDecoder_readFrame(dec, arena, &f0));
    assert(MediaFrame_isValid(&f0));
    assert(MediaPool_contains(pool, f0.data));
    assert(f0.frameIndex == 0u && f0.ptsUs == 0u);
    assert(f0.data[3] == 255u);

    MediaFrame f1;
    assert(VideoDecoder_readFrame(dec, arena, &f1));
    assert(MediaFrame_isValid(&f1));
    assert(f1.frameIndex == 1u && f1.ptsUs > 0u);
    assert(f1.data != f0.data);

    MediaArena_reset(arena);
    assert(MediaArena_usedBytes(arena) == 0u);

    assert(VideoDecoder_seekUs(dec, 50000u));
    MediaFrame fSeek;
    assert(VideoDecoder_readFrame(dec, arena, &fSeek));
    assert(MediaFrame_isValid(&fSeek));
    assert(fSeek.frameIndex == 3u);
    assert(fSeek.data == f0.data);

    VideoDecoder_destroy(&dec);
    MediaArena_destroy(&arena);
    MediaPool_destroy(&pool);

    VideoDecoder missingNull = VideoDecoder_avf(nullptr);
    assert(missingNull.pointer == nullptr);
    VideoDecoder missingFile = VideoDecoder_avf("/nonexistent/datamosh/missing_clip.mp4");
    assert(missingFile.pointer == nullptr);
}

static u32 s_frameReadyNotifications = 0u;

static fn onTestFrameReady(any ud)
{
    (discard) ud;
    __atomic_add_fetch(&s_frameReadyNotifications, 1u, __ATOMIC_RELAXED);
}

static fn testVideoStreamAndFastForward()
{
    __atomic_store_n(&s_frameReadyNotifications, 0u, __ATOMIC_RELAXED);
    ImagePool imgPool = ImagePool(4u * 1024u * 1024u);
    assert(imgPool.pointer != nullptr);
    Graphics g = Graphics(imgPool);
    assert(g.pointer != nullptr);
    ImageArena uploadArena = ImageArena(imgPool, IMAGE_MEMORY_SHARED, 0u);
    assert(uploadArena.pointer != nullptr);

    VideoStream stream = VideoStream();
    assert(stream.pointer != nullptr);
    VideoStream_setOnFrameReady(stream, onTestFrameReady, nullptr);
    VideoStream_bindGraphics(stream, g, uploadArena);
    assert(VideoStream_openSynthetic(stream, 64u, 32u, 30u, 90u));
    assert(VideoStream_hasFrame(stream));
    assert(!VideoStream_isUsingBacking(stream));

    u64 seq0 = 0u;
    const Image *held = VideoStream_swapImage(stream, nullptr, &seq0);
    assert(held != nullptr);
    assert(Image_isGraphics(held));
    assert(Image_width(held) == 64u && Image_height(held) == 32u);
    assert(seq0 >= 1u);

    assert(VideoStream_seekUs(stream, 400000ULL));
    for (u32 wait = 0u; wait < 40u; wait++) {
        if (VideoStream_frontSeq(stream) > seq0 && !VideoStream_hasPendingWork(stream))
            break;

        sleepMs(5u);
    }
    assert(VideoStream_fastForwardFrames(stream) > 0u);

    u64 seqFf = seq0;
    held = VideoStream_swapImage(stream, held, &seqFf);
    assert(held != nullptr);
    assert(seqFf > seq0);

    assert(VideoStream_seekUs(stream, 0u));
    for (u32 wait = 0u; wait < 40u; wait++) {
        if (VideoStream_frontSeq(stream) > seqFf && !VideoStream_hasPendingWork(stream))
            break;

        sleepMs(5u);
    }
    u64 seqZero = seqFf;
    held = VideoStream_swapImage(stream, held, &seqZero);
    assert(held != nullptr && seqZero > seqFf);

    u32 notifBefore = __atomic_load_n(&s_frameReadyNotifications, __ATOMIC_RELAXED);
    VideoStream_play(stream);
    assert(VideoStream_isPlaying(stream));
    u64 seqCur = seqZero;
    u32 swaps = 0u;
    for (u32 wait = 0u; wait < 50u; wait++) {
        u64 nextSeq = seqCur;
        const Image *nextImg = VideoStream_swapImage(stream, held, &nextSeq);
        if (nextImg && nextSeq != seqCur) {
            held = nextImg;
            seqCur = nextSeq;
            swaps++;
            if (swaps >= 4u)
                break;
        }
        sleepMs(5u);
    }
    assert(swaps >= 4u);
    assert(__atomic_load_n(&s_frameReadyNotifications, __ATOMIC_RELAXED) > notifBefore);
    VideoStream_pause(stream);
    assert(!VideoStream_isPlaying(stream));

    VideoStream_releaseImage(stream, held);
    VideoStream_setOnFrameReady(stream, nullptr, nullptr);

    assert(VideoStream_openSynthetic(stream, 1920u, 1080u, 30u, 4u));
    u64 seqHd = 0u;
    const Image *hdImg = VideoStream_swapImage(stream, nullptr, &seqHd);
    assert(hdImg != nullptr);
    assert(Image_width(hdImg) == 1920u && Image_height(hdImg) == 1080u);
    VideoStream_releaseImage(stream, hdImg);

    VideoStream_destroy(&stream);
    ImageArena_destroy(&uploadArena);
    Graphics_destroy(&g);
    ImagePool_destroy(&imgPool);
}

i32 main()
{
    testMediaPoolAndDecoder();
    testVideoStreamAndFastForward();
    testVideoStreamZeroCopyBacking();
    Datamosh_shutdown();
    Graphvex_arenaShutdown();
    print("datamosh_test: PASS");
    return 0;
}
