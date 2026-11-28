#include "vex.h"
#include "stream/video_stream_internal.h"
#include "nio/datamosh_memory.h"

#if defined(VEX_PLATFORM_APPLE)
#include "avf/avf_decoder.h"
#endif

#include <math.h>
#include <string.h>
#include <time.h>

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: VideoStream (datamosh/stream/video_stream.c)
 * ============================================================================
 * Dedicated per-video background decode, real-time playback pacing, and
 * coalesced fast-forward scrub stream owned by datamosh. Runs off the UI/Frame
 * thread so window rendering never stalls on decoding or seeking.
 *
 * When bound to a direct-surface Graphics context and a backing-capable
 * VideoDecoder (such as Apple AVFoundation IOSurface + Metal), decoded frames
 * flow directly into double-buffered GraphicsBackingImage slots with zero CPU
 * pixel copies. Synthetic and software streams fall back cleanly to isolated
 * double-buffered MediaArenas inside MediaPool with on-demand upload to the
 * bound ImageArena. Both paths expose universal Image currency to consumers.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: VideoStream (stream/video_stream.c)
 * ============================================================================
 * Dedicated video playback and scrub thread emitting universal Image frames.
 *
 * --CONSTANTS----------------------------
 * private  const u32   VIDEO_STREAM_SLOT_COUNT         strict double-buffer count (2)
 * private  const bytes VIDEO_STREAM_POOL_BYTES         initial MediaPool size (4 MiB)
 * private  const u32   VIDEO_STREAM_CATCHUP_LIMIT      max catchup frames per tick (8)
 * private  const u64   VIDEO_STREAM_FF_WINDOW_US       fast-forward scrub window (1.5s)
 * private  const u32   VIDEO_STREAM_FF_MAX_FRAMES      max fast-forward burst frames (48)
 * private  const u64   VIDEO_STREAM_JOIN_TIMEOUT_US    bounded shutdown wait (2s)
 *
 * --CONSTRUCTORS-------------------------
 * public   VideoStream_0                               allocates stream + MediaPool
 *
 * --FUNCTIONS----------------------------
 * public   VideoStream_destroy                         bounded stop + full resource release
 * public   VideoStream_bindGraphics                    binds Graphics + fallback ImageArena
 * public   VideoStream_openDecoder/openFile/Synthetic  installs decoder + starts thread
 * public   VideoStream_play/pause/togglePlay/seekUs    transport + coalesced scrub controls
 * public   VideoStream_tryAcquireImage/acquireImage    pins newest universal Image slot
 * public   VideoStream_releaseImage                    unpins slot for background recycling
 * public   VideoStream_acquireMediaFrame               acquires CPU MediaFrame descriptor
 * private  videoStreamDecodeLoop                       dedicated real-time decode thread
 * private  videoStreamFastForward                      sequential scrub decode burst
 *
 * --GETTERS------------------------------
 * public   VideoStream_isPlaying/isUsingBacking        active state queries
 * public   VideoStream_hasFrame/hasPendingWork         readiness and activity checks
 * public   VideoStream_frontSeq/fastForwardFrames      monotonic counters
 * public   VideoStream_positionUs/durationUs/progress  clock queries
 * public   VideoStream_streamInfo                      cached VideoStreamInfo
 *
 * --SETTERS------------------------------
 * public   VideoStream_setLoop/setRate                 transport parameter setters
 * ============================================================================
 */

;;GETTER
static MediaPool *VideoStream_poolField(const VideoStream *s)
{
    if (!s)
        return nullptr;

    return (*s).mediaPool;
}

;;SETTER
static fn VideoStream_setPoolField(VideoStream *s, MediaPool *p)
{
    if (!s)
        return;

    (*s).mediaPool = p;
}

;;GETTER
static MediaArena *VideoStream_arenaSlot(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return (*s).mediaArenas[slot];
}

;;SETTER
static fn VideoStream_setArenaSlot(VideoStream *s, u32 slot, MediaArena *a)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).mediaArenas[slot] = a;
}

;;GETTER
static VideoDecoder *VideoStream_decoderField(const VideoStream *s)
{
    if (!s)
        return nullptr;

    return (*s).decoder;
}

;;SETTER
static fn VideoStream_setDecoderField(VideoStream *s, VideoDecoder *d)
{
    if (!s)
        return;

    (*s).decoder = d;
}

;;GETTER
static VideoStreamInfo VideoStream_infoField(const VideoStream *s)
{
    VideoStreamInfo empty;
    memset(&empty, 0, sizeof(VideoStreamInfo));
    if (!s)
        return empty;

    return (*s).info;
}

;;SETTER
static fn VideoStream_setInfoField(VideoStream *s, VideoStreamInfo info)
{
    if (!s)
        return;

    (*s).info = info;
}

;;GETTER
static Graphics *VideoStream_graphicsField(const VideoStream *s)
{
    if (!s)
        return nullptr;

    return (*s).graphics;
}

;;SETTER
static fn VideoStream_setGraphicsField(VideoStream *s, Graphics *g)
{
    if (!s)
        return;

    (*s).graphics = g;
}

;;GETTER
static ImageArena *VideoStream_uploadArenaField(const VideoStream *s)
{
    if (!s)
        return nullptr;

    return (*s).uploadArena;
}

;;SETTER
static fn VideoStream_setUploadArenaField(VideoStream *s, ImageArena *a)
{
    if (!s)
        return;

    (*s).uploadArena = a;
}

;;GETTER
static GraphicsBackingImage *VideoStream_backingSlotMut(VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*s).backingSlots[slot];
}

;;GETTER
static const GraphicsBackingImage *VideoStream_backingSlotConst(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*s).backingSlots[slot];
}

;;SETTER
static fn VideoStream_setBackingSlot(VideoStream *s, u32 slot, GraphicsBackingImage img)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).backingSlots[slot] = img;
}

;;GETTER
static GraphicsImage *VideoStream_uploadSlotMut(VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*s).uploadSlots[slot];
}

;;GETTER
static const GraphicsImage *VideoStream_uploadSlotConst(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*s).uploadSlots[slot];
}

;;SETTER
static fn VideoStream_setUploadSlot(VideoStream *s, u32 slot, GraphicsImage img)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).uploadSlots[slot] = img;
}

;;GETTER
static MediaFrame VideoStream_mediaSlotField(const VideoStream *s, u32 slot)
{
    MediaFrame empty;
    memset(&empty, 0, sizeof(MediaFrame));
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return empty;

    return (*s).mediaSlots[slot];
}

;;SETTER
static fn VideoStream_setMediaSlotField(VideoStream *s, u32 slot, MediaFrame f)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).mediaSlots[slot] = f;
}

;;GETTER
static bool VideoStream_slotIsBackingField(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return false;

    return (*s).slotIsBacking[slot];
}

;;SETTER
static fn VideoStream_setSlotIsBackingField(VideoStream *s, u32 slot, bool v)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).slotIsBacking[slot] = v;
}

;;GETTER
static u64 VideoStream_slotSeqField(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*s).slotSeq[slot];
}

;;SETTER
static fn VideoStream_setSlotSeqField(VideoStream *s, u32 slot, u64 seq)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).slotSeq[slot] = seq;
}

;;GETTER
static u64 VideoStream_slotUploadedSeqField(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*s).slotUploadedSeq[slot];
}

;;SETTER
static fn VideoStream_setSlotUploadedSeqField(VideoStream *s, u32 slot, u64 seq)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).slotUploadedSeq[slot] = seq;
}

;;GETTER
static u32 VideoStream_slotRefField(const VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*s).slotRefCount[slot];
}

;;SETTER
static fn VideoStream_setSlotRefField(VideoStream *s, u32 slot, u32 rc)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*s).slotRefCount[slot] = rc;
}

;;GETTER
static u32 VideoStream_frontSlotField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).frontSlot;
}

;;SETTER
static fn VideoStream_setFrontSlotField(VideoStream *s, u32 slot)
{
    if (!s)
        return;

    (*s).frontSlot = slot & 1u;
}

;;GETTER
static u64 VideoStream_frontSeqField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).frontSeq;
}

;;SETTER
static fn VideoStream_setFrontSeqField(VideoStream *s, u64 seq)
{
    if (!s)
        return;

    (*s).frontSeq = seq;
}

;;GETTER
static bool VideoStream_hasFrameField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).hasFrame;
}

;;SETTER
static fn VideoStream_setHasFrameField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).hasFrame = v;
}

;;GETTER
static bool VideoStream_usingBackingField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).usingBacking;
}

;;SETTER
static fn VideoStream_setUsingBackingField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).usingBacking = v;
}

;;GETTER
static thread *VideoStream_threadPtr(VideoStream *s)
{
    if (!s)
        return nullptr;

    return &(*s).decodeThread;
}

;;GETTER
static pthread_mutex_t *VideoStream_lockPtr(VideoStream *s)
{
    if (!s)
        return nullptr;

    return &(*s).lock;
}

;;GETTER
static pthread_cond_t *VideoStream_condPtr(VideoStream *s)
{
    if (!s)
        return nullptr;

    return &(*s).cond;
}

;;GETTER
static bool VideoStream_threadRunningField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).threadRunning;
}

;;SETTER
static fn VideoStream_setThreadRunningField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).threadRunning = v;
}

;;GETTER
static bool VideoStream_threadExitedField(const VideoStream *s)
{
    if (!s)
        return true;

    return (*s).threadExited;
}

;;SETTER
static fn VideoStream_setThreadExitedField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).threadExited = v;
}

;;GETTER
static bool VideoStream_stopRequestedField(const VideoStream *s)
{
    if (!s)
        return true;

    return (*s).stopRequested;
}

;;SETTER
static fn VideoStream_setStopRequestedField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).stopRequested = v;
}

;;GETTER
static bool VideoStream_playingField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).playing;
}

;;SETTER
static fn VideoStream_setPlayingField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).playing = v;
}

;;GETTER
static bool VideoStream_loopField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).loop;
}

;;SETTER
static fn VideoStream_setLoopField(VideoStream *s, bool v)
{
    if (!s)
        return;

    (*s).loop = v;
}

;;GETTER
static f32 VideoStream_rateField(const VideoStream *s)
{
    if (!s)
        return 1.0f;

    return (*s).rate;
}

;;SETTER
static fn VideoStream_setRateField(VideoStream *s, f32 rate)
{
    if (!s)
        return;

    (*s).rate = rate;
}

;;GETTER
static u64 VideoStream_positionField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).positionUs;
}

;;SETTER
static fn VideoStream_setPositionField(VideoStream *s, u64 posUs)
{
    if (!s)
        return;

    (*s).positionUs = posUs;
}

;;GETTER
static u64 VideoStream_durationField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).durationUs;
}

;;SETTER
static fn VideoStream_setDurationField(VideoStream *s, u64 durUs)
{
    if (!s)
        return;

    (*s).durationUs = durUs;
}

;;GETTER
static u64 VideoStream_lastPtsField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).lastDecodedPtsUs;
}

;;SETTER
static fn VideoStream_setLastPtsField(VideoStream *s, u64 ptsUs)
{
    if (!s)
        return;

    (*s).lastDecodedPtsUs = ptsUs;
}

;;GETTER
static bool VideoStream_hasPendingSeekField(const VideoStream *s)
{
    if (!s)
        return false;

    return (*s).hasPendingSeek;
}

;;GETTER
static u64 VideoStream_pendingSeekField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).pendingSeekUs;
}

;;SETTER
static fn VideoStream_setPendingSeekField(VideoStream *s, bool pending, u64 targetUs)
{
    if (!s)
        return;

    (*s).hasPendingSeek = pending;
    (*s).pendingSeekUs = targetUs;
}

;;GETTER
static u64 VideoStream_ffFramesField(const VideoStream *s)
{
    if (!s)
        return 0u;

    return (*s).fastForwardFrames;
}

;;SETTER
static fn VideoStream_setFfFramesField(VideoStream *s, u64 count)
{
    if (!s)
        return;

    (*s).fastForwardFrames = count;
}

static u64 streamMonotonicUs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64) ts.tv_sec * 1000000ULL + (u64) ((i64) ts.tv_nsec / 1000LL);
}

;;GETTER
static i64 streamTimespecNsec(const struct timespec *ts)
{
    if (!ts)
        return 0;

    return (i64) (*ts).tv_nsec;
}

;;SETTER
static fn streamTimespecAddUs(struct timespec *ts, u64 addUs)
{
    if (!ts)
        return;

    u64 addNs = addUs * 1000ULL;
    (*ts).tv_sec += (timestamp) (addNs / 1000000000ULL);
    i64 nextNsec = streamTimespecNsec(ts) + (i64) (addNs % 1000000000ULL);
    if (nextNsec >= 1000000000LL) {
        (*ts).tv_sec += 1;
        nextNsec -= 1000000000LL;
    }
    (*ts).tv_nsec = nextNsec;
}

static u64 streamFrameStepUs(VideoStreamInfo info)
{
    u64 step = 33333ULL;
    if (info.fpsNum > 0u && info.fpsDen > 0u)
        step = (1000000ULL * (u64) info.fpsDen) / (u64) info.fpsNum;

    if (step < 1000ULL)
        step = 1000ULL;

    return step;
}

static bool streamCanUseBacking(const Graphics *g, const VideoDecoder *dec)
{
    if (!g || !dec)
        return false;

    return Graphics_supportsDirectSurface(g) && VideoDecoder_supportsBacking(dec);
}

static fn streamReleaseBackingSlots(VideoStream *s)
{
    if (!s)
        return;

    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        GraphicsBackingImage *b = VideoStream_backingSlotMut(s, i);
        if (b && GraphicsBackingImage_isValid(b))
            GraphicsBackingImage_destroy(b);

        VideoStream_setSlotIsBackingField(s, i, false);
    }
}

static fn streamReleaseUploadSlots(VideoStream *s)
{
    if (!s)
        return;

    ImageArena *arena = VideoStream_uploadArenaField(s);
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        const GraphicsImage *u = VideoStream_uploadSlotConst(s, i);
        if (u && GraphicsImage_isValid(u) && arena)
            ImageArena_free(arena, GraphicsImage_data(u));

        VideoStream_setUploadSlot(s, i, GraphicsImage());
        VideoStream_setSlotUploadedSeqField(s, i, 0u);
    }
}

static bool streamEnsureMediaCapacity(VideoStream *s, MediaPixelFormat fmt, u32 width, u32 height)
{
    if (!s)
        return false;

    bytes needFrame = MediaPixelFormat_frameBytes(fmt, width, height, nullptr);
    bytes wantCap = needFrame * 2u + 1024u * 1024u;
    if (wantCap < VIDEO_STREAM_POOL_BYTES)
        wantCap = VIDEO_STREAM_POOL_BYTES;

    MediaPool *pool = VideoStream_poolField(s);
    MediaArena *a0 = VideoStream_arenaSlot(s, 0u);
    MediaArena *a1 = VideoStream_arenaSlot(s, 1u);
    if (pool && a0 && a1 &&
        MediaArena_capacityBytes(a0) >= needFrame &&
        MediaArena_capacityBytes(a1) >= needFrame) {
        return true;
    }

    if (a0) {
        MediaArena_destroy(a0);
        VideoStream_setArenaSlot(s, 0u, nullptr);
    }
    if (a1) {
        MediaArena_destroy(a1);
        VideoStream_setArenaSlot(s, 1u, nullptr);
    }
    if (pool) {
        MediaPool_destroy(pool);
        VideoStream_setPoolField(s, nullptr);
    }

    MediaPool *nextPool = MediaPool(wantCap);
    if (!nextPool)
        return false;

    bytes halfCap = MediaPool_capacityBytes(nextPool) / 2u;
    MediaArena *nextA0 = MediaArena(nextPool, halfCap);
    MediaArena *nextA1 = MediaArena(nextPool, halfCap);
    if (!nextA0 || !nextA1) {
        MediaArena_destroy(nextA0);
        MediaArena_destroy(nextA1);
        MediaPool_destroy(nextPool);
        return false;
    }

    VideoStream_setPoolField(s, nextPool);
    VideoStream_setArenaSlot(s, 0u, nextA0);
    VideoStream_setArenaSlot(s, 1u, nextA1);
    return true;
}

static bool streamSelectWriteSlotLocked(const VideoStream *s, u32 *outSlot)
{
    if (!s || !outSlot)
        return false;

    u32 front = VideoStream_frontSlotField(s);
    u32 back = 1u - front;
    if (VideoStream_slotRefField(s, back) == 0u) {
        *outSlot = back;
        return true;
    }
    if (VideoStream_slotRefField(s, front) == 0u) {
        *outSlot = front;
        return true;
    }
    return false;
}

static bool streamUploadSlotLocked(VideoStream *s, u32 slot)
{
    if (!s || slot >= VIDEO_STREAM_SLOT_COUNT)
        return false;

    Graphics *g = VideoStream_graphicsField(s);
    ImageArena *arena = VideoStream_uploadArenaField(s);
    if (!g || !arena)
        return false;

    MediaFrame frame = VideoStream_mediaSlotField(s, slot);
    if (!MediaFrame_isValid(&frame))
        return false;

    u64 seq = VideoStream_slotSeqField(s, slot);
    if (VideoStream_slotUploadedSeqField(s, slot) == seq &&
        GraphicsImage_isValid(VideoStream_uploadSlotConst(s, slot))) {
        return true;
    }

    u32 fw = frame.width;
    u32 fh = frame.height;
    PixelFormat targetFmt = (frame.format == MEDIA_PIXEL_NV12)
        ? PIXEL_FORMAT_NV12
        : PIXEL_FORMAT_RGBA8_UNORM;

    GraphicsImage *slotImg = VideoStream_uploadSlotMut(s, slot);
    if (!GraphicsImage_isValid(slotImg) ||
        GraphicsImage_width(slotImg) != fw ||
        GraphicsImage_height(slotImg) != fh ||
        GraphicsImage_format(slotImg) != targetFmt) {
        if (GraphicsImage_isValid(slotImg))
            ImageArena_free(arena, GraphicsImage_data(slotImg));

        GraphicsImage fresh = GraphicsImage(g, arena, fw, fh, targetFmt);
        if (!GraphicsImage_isValid(&fresh)) {
            VideoStream_setUploadSlot(s, slot, GraphicsImage());
            return false;
        }
        VideoStream_setUploadSlot(s, slot, fresh);
        slotImg = VideoStream_uploadSlotMut(s, slot);
    }

    const ImagePool *pool = ImageArena_pool(arena);
    if (!pool)
        pool = Graphics_pool(g);

    u8 *dst = (u8*) ImageMemory_map(pool, GraphicsImage_data(slotImg));
    if (targetFmt == PIXEL_FORMAT_NV12) {
        bytes copyBytes = GraphicsImage_byteSize(slotImg);
        if (frame.byteSize < copyBytes)
            copyBytes = frame.byteSize;

        if (dst)
            memcpy(dst, frame.data, copyBytes);
        else
            ImageMemory_write(pool, GraphicsImage_data(slotImg), frame.data, copyBytes);
    } else {
        u32 dstStride = GraphicsImage_strideBytes(slotImg);
        u32 srcStride = frame.strideBytes;
        bytes rowBytes = (bytes) fw * 4u;
        if (dst) {
            for (u32 y = 0u; y < fh; y++) {
                memcpy(dst + (bytes) y * (bytes) dstStride,
                       frame.data + (bytes) y * (bytes) srcStride,
                       rowBytes);
            }
        } else {
            vpointer dstAddr = GraphicsImage_data(slotImg);
            for (u32 y = 0u; y < fh; y++) {
                ImageMemory_write(pool,
                                  dstAddr + (u64) y * (u64) dstStride,
                                  frame.data + (bytes) y * (bytes) srcStride,
                                  rowBytes);
            }
        }
    }

    VideoStream_setSlotUploadedSeqField(s, slot, seq);
    return true;
}

static fn streamPublishBacking(VideoStream *s, u32 slot, GraphicsBackingImage backing, u64 ptsUs)
{
    if (!s || !GraphicsBackingImage_isValid(&backing))
        return;

    GraphicsBackingImage stale = GraphicsBackingImage();
    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_slotRefField(s, slot) > 0u) {
        u32 alt = 1u - slot;
        if (VideoStream_slotRefField(s, alt) == 0u) {
            slot = alt;
        } else {
            pthread_mutex_unlock(VideoStream_lockPtr(s));
            GraphicsBackingImage_destroy(&backing);
            return;
        }
    }

    GraphicsBackingImage *prev = VideoStream_backingSlotMut(s, slot);
    if (prev && GraphicsBackingImage_isValid(prev))
        stale = *prev;

    u64 nextSeq = VideoStream_frontSeqField(s) + 1u;
    VideoStream_setBackingSlot(s, slot, backing);
    VideoStream_setSlotIsBackingField(s, slot, true);
    VideoStream_setSlotSeqField(s, slot, nextSeq);
    VideoStream_setFrontSlotField(s, slot);
    VideoStream_setFrontSeqField(s, nextSeq);
    VideoStream_setLastPtsField(s, ptsUs);
    VideoStream_setHasFrameField(s, true);
    VideoStream_setUsingBackingField(s, true);
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (GraphicsBackingImage_isValid(&stale))
        GraphicsBackingImage_destroy(&stale);
}

static fn streamPublishMedia(VideoStream *s, u32 slot, MediaFrame frame)
{
    if (!s || !MediaFrame_isValid(&frame))
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    u64 nextSeq = VideoStream_frontSeqField(s) + 1u;
    VideoStream_setMediaSlotField(s, slot, frame);
    VideoStream_setSlotIsBackingField(s, slot, false);
    VideoStream_setSlotSeqField(s, slot, nextSeq);
    VideoStream_setFrontSlotField(s, slot);
    VideoStream_setFrontSeqField(s, nextSeq);
    VideoStream_setLastPtsField(s, frame.ptsUs);
    VideoStream_setHasFrameField(s, true);
    VideoStream_setUsingBackingField(s, false);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

static bool streamDecodeOne(VideoStream *s, VideoDecoder *dec, Graphics *g,
                            bool useBacking, u32 slot,
                            GraphicsBackingImage *outBacking, MediaFrame *outMedia,
                            u64 *outPtsUs)
{
    if (!s || !dec)
        return false;

    if (useBacking && g) {
        u64 ptsUs = 0u;
        u32 idx = 0u;
        GraphicsBackingImage backing = GraphicsBackingImage();
        if (VideoDecoder_readBacking(dec, g, &backing, &ptsUs, &idx)) {
            if (outBacking)
                *outBacking = backing;

            if (outPtsUs)
                *outPtsUs = ptsUs;

            return true;
        }
        return false;
    }

    MediaArena *arena = VideoStream_arenaSlot(s, slot);
    if (!arena)
        return false;

    MediaArena_reset(arena);
    MediaFrame frame;
    memset(&frame, 0, sizeof(MediaFrame));
    if (!VideoDecoder_readFrame(dec, arena, &frame))
        return false;

    if (outMedia)
        *outMedia = frame;

    if (outPtsUs)
        *outPtsUs = frame.ptsUs;

    return true;
}

static bool streamFastForward(VideoStream *s, VideoDecoder *dec, Graphics *g,
                              bool useBacking, u64 targetUs, u64 stepUs)
{
    u32 slot = 0u;
    pthread_mutex_lock(VideoStream_lockPtr(s));
    bool hasSlot = streamSelectWriteSlotLocked(s, &slot);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    if (!hasSlot)
        return false;

    GraphicsBackingImage lastBacking = GraphicsBackingImage();
    MediaFrame lastMedia;
    memset(&lastMedia, 0, sizeof(MediaFrame));
    u64 lastPts = 0u;
    bool gotGood = false;
    u64 ffDecoded = 0u;

    for (u32 step = 0u; step < VIDEO_STREAM_FF_MAX_FRAMES; step++) {
        pthread_mutex_lock(VideoStream_lockPtr(s));
        bool interrupted = VideoStream_stopRequestedField(s) || VideoStream_hasPendingSeekField(s);
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        if (interrupted)
            break;

        GraphicsBackingImage nextBacking = GraphicsBackingImage();
        MediaFrame nextMedia;
        memset(&nextMedia, 0, sizeof(MediaFrame));
        u64 ptsUs = 0u;
        if (!streamDecodeOne(s, dec, g, useBacking, slot, &nextBacking, &nextMedia, &ptsUs))
            break;

        ffDecoded++;
        if (useBacking) {
            if (GraphicsBackingImage_isValid(&lastBacking))
                GraphicsBackingImage_destroy(&lastBacking);

            lastBacking = nextBacking;
        } else {
            lastMedia = nextMedia;
        }
        lastPts = ptsUs;
        gotGood = true;

        bool reached = (ptsUs + stepUs > targetUs);
        if (reached)
            break;

        if (((step + 1u) % VIDEO_STREAM_FF_PUBLISH_STRIDE) == 0u) {
            if (useBacking) {
                streamPublishBacking(s, slot, lastBacking, lastPts);
                lastBacking = GraphicsBackingImage();
                gotGood = false;
            } else {
                streamPublishMedia(s, slot, lastMedia);
                gotGood = false;
            }
            pthread_mutex_lock(VideoStream_lockPtr(s));
            if (!streamSelectWriteSlotLocked(s, &slot)) {
                pthread_mutex_unlock(VideoStream_lockPtr(s));
                break;
            }
            pthread_mutex_unlock(VideoStream_lockPtr(s));
        }
    }

    if (ffDecoded > 0u) {
        pthread_mutex_lock(VideoStream_lockPtr(s));
        VideoStream_setFfFramesField(s, VideoStream_ffFramesField(s) + ffDecoded);
        pthread_mutex_unlock(VideoStream_lockPtr(s));
    }

    if (gotGood) {
        if (useBacking)
            streamPublishBacking(s, slot, lastBacking, lastPts);
        else
            streamPublishMedia(s, slot, lastMedia);
    }
    return ffDecoded > 0u;
}

static any videoStreamDecodeLoop(any arg)
{
    VideoStream *s = (VideoStream*) arg;
    if (!s)
        return nullptr;

    u64 prevWallUs = streamMonotonicUs();
    for (;;) {
        pthread_mutex_lock(VideoStream_lockPtr(s));
        for (;;) {
            if (VideoStream_stopRequestedField(s)) {
                VideoStream_setThreadExitedField(s, true);
                pthread_cond_broadcast(VideoStream_condPtr(s));
                pthread_mutex_unlock(VideoStream_lockPtr(s));
                return nullptr;
            }
            bool hasWork = VideoStream_hasPendingSeekField(s) ||
                           (VideoStream_playingField(s) && VideoStream_decoderField(s) != nullptr);
            if (hasWork)
                break;

            pthread_cond_wait(VideoStream_condPtr(s), VideoStream_lockPtr(s));
            prevWallUs = streamMonotonicUs();
        }

        VideoDecoder *dec = VideoStream_decoderField(s);
        Graphics *g = VideoStream_graphicsField(s);
        bool useBacking = streamCanUseBacking(g, dec);
        bool doSeek = VideoStream_hasPendingSeekField(s);
        u64 seekTarget = VideoStream_pendingSeekField(s);
        if (doSeek)
            VideoStream_setPendingSeekField(s, false, 0u);

        bool playing = VideoStream_playingField(s);
        bool loop = VideoStream_loopField(s);
        f32 rate = VideoStream_rateField(s);
        u64 durUs = VideoStream_durationField(s);
        u64 stepUs = streamFrameStepUs(VideoStream_infoField(s));
        u64 lastPts = VideoStream_lastPtsField(s);
        bool hasFrame = VideoStream_hasFrameField(s);

        u64 nowUs = streamMonotonicUs();
        u64 wallDtUs = nowUs > prevWallUs ? (nowUs - prevWallUs) : 0u;
        prevWallUs = nowUs;
        if (wallDtUs > 250000ULL)
            wallDtUs = 250000ULL;

        u64 targetPosUs = VideoStream_positionField(s);
        if (doSeek) {
            targetPosUs = seekTarget;
            VideoStream_setPositionField(s, targetPosUs);
        } else if (playing && wallDtUs > 0u) {
            u64 scaled = (u64) ((d64) wallDtUs * (d64) rate + 0.5);
            if (scaled == 0u)
                scaled = 1u;

            targetPosUs += scaled;
            if (durUs > 0u && targetPosUs >= durUs) {
                if (loop) {
                    targetPosUs = targetPosUs % durUs;
                    doSeek = true;
                    seekTarget = targetPosUs;
                } else {
                    targetPosUs = durUs;
                    VideoStream_setPlayingField(s, false);
                    playing = false;
                }
            }
            VideoStream_setPositionField(s, targetPosUs);
        }

        u32 writeSlot = 0u;
        bool hasWriteSlot = streamSelectWriteSlotLocked(s, &writeSlot);
        pthread_mutex_unlock(VideoStream_lockPtr(s));

        if (!dec)
            continue;

        if (!hasWriteSlot) {
            pthread_mutex_lock(VideoStream_lockPtr(s));
            if (!VideoStream_stopRequestedField(s)) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                streamTimespecAddUs(&ts, 2000ULL);
                pthread_cond_timedwait(VideoStream_condPtr(s), VideoStream_lockPtr(s), &ts);
            }
            pthread_mutex_unlock(VideoStream_lockPtr(s));
            continue;
        }

        if (doSeek) {
            bool canFastForward = hasFrame &&
                                  seekTarget > lastPts &&
                                  (seekTarget - lastPts) <= VIDEO_STREAM_FF_WINDOW_US &&
                                  (seekTarget - lastPts) <= stepUs * (u64) VIDEO_STREAM_FF_MAX_FRAMES;
            if (canFastForward) {
                if (streamFastForward(s, dec, g, useBacking, seekTarget, stepUs))
                    continue;
            }

            if (VideoDecoder_seekUs(dec, seekTarget)) {
                GraphicsBackingImage backing = GraphicsBackingImage();
                MediaFrame frame;
                memset(&frame, 0, sizeof(MediaFrame));
                u64 ptsUs = 0u;
                if (streamDecodeOne(s, dec, g, useBacking, writeSlot, &backing, &frame, &ptsUs)) {
                    if (useBacking)
                        streamPublishBacking(s, writeSlot, backing, ptsUs);
                    else
                        streamPublishMedia(s, writeSlot, frame);
                }
            }
            continue;
        }

        if (playing && (!hasFrame || targetPosUs >= lastPts + stepUs)) {
            u64 gap = targetPosUs > lastPts ? (targetPosUs - lastPts) : 0u;
            if (gap > stepUs * (u64) VIDEO_STREAM_CATCHUP_LIMIT) {
                if (VideoDecoder_seekUs(dec, targetPosUs)) {
                    GraphicsBackingImage backing = GraphicsBackingImage();
                    MediaFrame frame;
                    memset(&frame, 0, sizeof(MediaFrame));
                    u64 ptsUs = 0u;
                    if (streamDecodeOne(s, dec, g, useBacking, writeSlot, &backing, &frame, &ptsUs)) {
                        if (useBacking)
                            streamPublishBacking(s, writeSlot, backing, ptsUs);
                        else
                            streamPublishMedia(s, writeSlot, frame);
                    }
                }
            } else {
                GraphicsBackingImage lastBacking = GraphicsBackingImage();
                MediaFrame lastMedia;
                memset(&lastMedia, 0, sizeof(MediaFrame));
                u64 lastDecodedPts = 0u;
                bool gotGood = false;
                for (u32 step = 0u; step < VIDEO_STREAM_CATCHUP_LIMIT; step++) {
                    GraphicsBackingImage nextBacking = GraphicsBackingImage();
                    MediaFrame nextMedia;
                    memset(&nextMedia, 0, sizeof(MediaFrame));
                    u64 ptsUs = 0u;
                    if (!streamDecodeOne(s, dec, g, useBacking, writeSlot,
                                         &nextBacking, &nextMedia, &ptsUs)) {
                        if (loop && VideoDecoder_seekUs(dec, 0u)) {
                            pthread_mutex_lock(VideoStream_lockPtr(s));
                            VideoStream_setPositionField(s, 0u);
                            pthread_mutex_unlock(VideoStream_lockPtr(s));
                            if (streamDecodeOne(s, dec, g, useBacking, writeSlot,
                                                &nextBacking, &nextMedia, &ptsUs)) {
                                if (useBacking) {
                                    if (GraphicsBackingImage_isValid(&lastBacking))
                                        GraphicsBackingImage_destroy(&lastBacking);

                                    lastBacking = nextBacking;
                                } else {
                                    lastMedia = nextMedia;
                                }
                                lastDecodedPts = ptsUs;
                                gotGood = true;
                            }
                        } else {
                            pthread_mutex_lock(VideoStream_lockPtr(s));
                            VideoStream_setPlayingField(s, false);
                            pthread_mutex_unlock(VideoStream_lockPtr(s));
                        }
                        break;
                    }
                    if (useBacking) {
                        if (GraphicsBackingImage_isValid(&lastBacking))
                            GraphicsBackingImage_destroy(&lastBacking);

                        lastBacking = nextBacking;
                    } else {
                        lastMedia = nextMedia;
                    }
                    lastDecodedPts = ptsUs;
                    gotGood = true;
                    if (ptsUs + stepUs > targetPosUs)
                        break;
                }
                if (gotGood) {
                    if (useBacking)
                        streamPublishBacking(s, writeSlot, lastBacking, lastDecodedPts);
                    else
                        streamPublishMedia(s, writeSlot, lastMedia);
                }
            }
            continue;
        }

        pthread_mutex_lock(VideoStream_lockPtr(s));
        if (!VideoStream_stopRequestedField(s) &&
            !VideoStream_hasPendingSeekField(s) &&
            VideoStream_playingField(s)) {
            u64 waitUs = stepUs > 2000ULL ? (stepUs / 2ULL) : 1000ULL;
            if (waitUs > 8000ULL)
                waitUs = 8000ULL;

            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            streamTimespecAddUs(&ts, waitUs);
            pthread_cond_timedwait(VideoStream_condPtr(s), VideoStream_lockPtr(s), &ts);
        }
        pthread_mutex_unlock(VideoStream_lockPtr(s));
    }
}

static fn videoStreamStopThread(VideoStream *s)
{
    if (!s || !VideoStream_threadRunningField(s))
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setStopRequestedField(s, true);
    pthread_cond_broadcast(VideoStream_condPtr(s));

    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    streamTimespecAddUs(&deadline, VIDEO_STREAM_JOIN_TIMEOUT_US);
    while (!VideoStream_threadExitedField(s)) {
        i32 rc = pthread_cond_timedwait(VideoStream_condPtr(s), VideoStream_lockPtr(s), &deadline);
        if (rc != 0)
            break;
    }
    bool exited = VideoStream_threadExitedField(s);
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (exited) {
        pthread_join(*VideoStream_threadPtr(s), nullptr);
    } else {
        THROW("VideoStream: decode thread exceeded bounded shutdown timeout");
        pthread_detach(*VideoStream_threadPtr(s));
    }
    VideoStream_setThreadRunningField(s, false);
    VideoStream_setStopRequestedField(s, false);
    VideoStream_setThreadExitedField(s, false);
}

static bool videoStreamStartThread(VideoStream *s)
{
    if (!s || VideoStream_threadRunningField(s))
        return true;

    VideoStream_setStopRequestedField(s, false);
    VideoStream_setThreadExitedField(s, false);
    if (pthread_create(VideoStream_threadPtr(s), nullptr, videoStreamDecodeLoop, s) != 0)
        return false;

    VideoStream_setThreadRunningField(s, true);
    return true;
}

;;CONSTRUCTOR
VideoStream *VideoStream_0()
{
    VideoStream *s = (VideoStream*) MemoryArena_alloc(Datamosh_arena(), 0, sizeof(VideoStream));
    if (!s)
        return nullptr;

    memset(s, 0, sizeof(VideoStream));
    MediaPool *pool = MediaPool(VIDEO_STREAM_POOL_BYTES);
    bytes halfCap = pool ? (MediaPool_capacityBytes(pool) / 2u) : 0u;
    MediaArena *a0 = pool ? MediaArena(pool, halfCap) : nullptr;
    MediaArena *a1 = pool ? MediaArena(pool, halfCap) : nullptr;
    if (!pool || !a0 || !a1) {
        MediaArena_destroy(a0);
        MediaArena_destroy(a1);
        MediaPool_destroy(pool);
        MemoryArena_free(Datamosh_arena(), s);
        return nullptr;
    }

    pthread_mutex_init(VideoStream_lockPtr(s), nullptr);
    pthread_cond_init(VideoStream_condPtr(s), nullptr);
    VideoStream_setPoolField(s, pool);
    VideoStream_setArenaSlot(s, 0u, a0);
    VideoStream_setArenaSlot(s, 1u, a1);
    VideoStream_setRateField(s, 1.0f);
    VideoStream_setLoopField(s, true);
    return s;
}

;;DECONSTRUCT
fn VideoStream_destroy(VideoStream *s)
{
    if (!s)
        return;

    videoStreamStopThread(s);

    VideoDecoder *dec = VideoStream_decoderField(s);
    if (dec) {
        VideoDecoder_destroy(dec);
        VideoStream_setDecoderField(s, nullptr);
    }

    streamReleaseBackingSlots(s);
    streamReleaseUploadSlots(s);

    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        MediaArena *arena = VideoStream_arenaSlot(s, i);
        if (arena) {
            MediaArena_destroy(arena);
            VideoStream_setArenaSlot(s, i, nullptr);
        }
    }

    MediaPool *pool = VideoStream_poolField(s);
    if (pool) {
        MediaPool_destroy(pool);
        VideoStream_setPoolField(s, nullptr);
    }

    pthread_cond_destroy(VideoStream_condPtr(s));
    pthread_mutex_destroy(VideoStream_lockPtr(s));
    MemoryArena_free(Datamosh_arena(), s);
}

fn VideoStream_bindGraphics(VideoStream *s, Graphics *g, ImageArena *uploadArena)
{
    if (!s)
        return;

    bool wasRunning = VideoStream_threadRunningField(s);
    if (wasRunning && VideoStream_graphicsField(s) != g)
        videoStreamStopThread(s);

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_graphicsField(s) != g)
        streamReleaseBackingSlots(s);

    if (VideoStream_graphicsField(s) != g || VideoStream_uploadArenaField(s) != uploadArena)
        streamReleaseUploadSlots(s);

    VideoStream_setGraphicsField(s, g);
    VideoStream_setUploadArenaField(s, uploadArena);
    VideoDecoder *dec = VideoStream_decoderField(s);
    VideoStream_setUsingBackingField(s, streamCanUseBacking(g, dec));
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (wasRunning && dec)
        (discard) videoStreamStartThread(s);
}

bool VideoStream_openDecoder(VideoStream *s, VideoDecoder *decoder)
{
    if (!s || !decoder)
        return false;

    videoStreamStopThread(s);

    VideoStreamInfo info = VideoDecoder_streamInfo(decoder);
    if (!streamEnsureMediaCapacity(s, info.format, info.width, info.height)) {
        VideoDecoder_destroy(decoder);
        return false;
    }

    streamReleaseBackingSlots(s);
    streamReleaseUploadSlots(s);

    VideoDecoder *prev = VideoStream_decoderField(s);
    if (prev)
        VideoDecoder_destroy(prev);

    VideoStream_setDecoderField(s, decoder);
    VideoStream_setInfoField(s, info);
    VideoStream_setPositionField(s, 0u);
    VideoStream_setDurationField(s, info.durationUs);
    VideoStream_setLastPtsField(s, 0u);
    VideoStream_setPendingSeekField(s, false, 0u);
    VideoStream_setHasFrameField(s, false);
    VideoStream_setPlayingField(s, false);
    VideoStream_setFrontSlotField(s, 0u);
    VideoStream_setFrontSeqField(s, 0u);
    VideoStream_setFfFramesField(s, 0u);
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        VideoStream_setSlotRefField(s, i, 0u);
        VideoStream_setSlotSeqField(s, i, 0u);
        VideoStream_setSlotUploadedSeqField(s, i, 0u);
    }

    Graphics *g = VideoStream_graphicsField(s);
    bool useBacking = streamCanUseBacking(g, decoder);
    GraphicsBackingImage backing = GraphicsBackingImage();
    MediaFrame firstFrame;
    memset(&firstFrame, 0, sizeof(MediaFrame));
    u64 ptsUs = 0u;
    if (!streamDecodeOne(s, decoder, g, useBacking, 0u, &backing, &firstFrame, &ptsUs)) {
        VideoDecoder_destroy(decoder);
        VideoStream_setDecoderField(s, nullptr);
        memset(&info, 0, sizeof(VideoStreamInfo));
        VideoStream_setInfoField(s, info);
        VideoStream_setDurationField(s, 0u);
        return false;
    }

    if (useBacking)
        streamPublishBacking(s, 0u, backing, ptsUs);
    else
        streamPublishMedia(s, 0u, firstFrame);

    (discard) videoStreamStartThread(s);
    return true;
}

bool VideoStream_openFile(VideoStream *s, string path)
{
    if (!s || !path || path[0] == '\0')
        return false;

#if defined(VEX_PLATFORM_APPLE)
    VideoDecoder *dec = VideoDecoder_avf(path);
    if (!dec)
        return false;

    return VideoStream_openDecoder(s, dec);
#else
    (discard) path;
    return false;
#endif
}

bool VideoStream_openSynthetic(VideoStream *s, u32 width, u32 height,
                               u32 fps, u32 frameCount)
{
    if (!s || width == 0u || height == 0u || frameCount == 0u)
        return false;

    VideoDecoder *dec = VideoDecoder_synthetic(width, height, fps, frameCount);
    if (!dec)
        return false;

    return VideoStream_openDecoder(s, dec);
}

fn VideoStream_play(VideoStream *s)
{
    if (!s)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_decoderField(s)) {
        u64 dur = VideoStream_durationField(s);
        if (dur > 0u && VideoStream_positionField(s) >= dur) {
            VideoStream_setPositionField(s, 0u);
            VideoStream_setPendingSeekField(s, true, 0u);
        }
        VideoStream_setPlayingField(s, true);
        pthread_cond_signal(VideoStream_condPtr(s));
    }
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

fn VideoStream_pause(VideoStream *s)
{
    if (!s)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setPlayingField(s, false);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

fn VideoStream_togglePlay(VideoStream *s)
{
    if (!s)
        return;

    if (VideoStream_isPlaying(s))
        VideoStream_pause(s);
    else
        VideoStream_play(s);
}

;;SETTER
fn VideoStream_setLoop(VideoStream *s, bool loop)
{
    if (!s)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setLoopField(s, loop);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

;;SETTER
fn VideoStream_setRate(VideoStream *s, f32 rate)
{
    if (!s || !isfinite(rate))
        return;

    f32 clamped = rate;
    if (clamped < 0.1f)
        clamped = 0.1f;

    if (clamped > 8.0f)
        clamped = 8.0f;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setRateField(s, clamped);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

bool VideoStream_seekUs(VideoStream *s, u64 targetUs)
{
    if (!s)
        return false;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (!VideoStream_decoderField(s)) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return false;
    }

    u64 dur = VideoStream_durationField(s);
    u64 clamped = targetUs;
    if (dur > 0u && clamped > dur)
        clamped = dur;

    VideoStream_setPositionField(s, clamped);
    VideoStream_setPendingSeekField(s, true, clamped);
    pthread_cond_signal(VideoStream_condPtr(s));
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return true;
}

static const Image *streamAcquireImageLocked(VideoStream *s, u64 *outSeq)
{
    if (!s || !VideoStream_hasFrameField(s))
        return nullptr;

    u32 slot = VideoStream_frontSlotField(s);
    const Image *result = nullptr;
    if (VideoStream_slotIsBackingField(s, slot)) {
        const GraphicsBackingImage *b = VideoStream_backingSlotConst(s, slot);
        if (b && GraphicsBackingImage_isValid(b))
            result = GraphicsBackingImage_imageConst(b);
    } else {
        if (streamUploadSlotLocked(s, slot)) {
            const GraphicsImage *u = VideoStream_uploadSlotConst(s, slot);
            if (u && GraphicsImage_isValid(u))
                result = GraphicsImage_imageConst(u);
        }
    }

    if (!result)
        return nullptr;

    VideoStream_setSlotRefField(s, slot, VideoStream_slotRefField(s, slot) + 1u);
    if (outSeq)
        *outSeq = VideoStream_slotSeqField(s, slot);

    return result;
}

const Image *VideoStream_tryAcquireImage(VideoStream *s, u64 *outSeq)
{
    if (!s)
        return nullptr;

    if (pthread_mutex_trylock(VideoStream_lockPtr(s)) != 0)
        return nullptr;

    const Image *img = streamAcquireImageLocked(s, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return img;
}

const Image *VideoStream_acquireImage(VideoStream *s, u64 *outSeq)
{
    if (!s)
        return nullptr;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    const Image *img = streamAcquireImageLocked(s, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return img;
}

fn VideoStream_releaseImage(VideoStream *s, const Image *img)
{
    if (!s || !img)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        const Image *bImg = GraphicsBackingImage_imageConst(VideoStream_backingSlotConst(s, i));
        const Image *uImg = GraphicsImage_imageConst(VideoStream_uploadSlotConst(s, i));
        if (img == bImg || img == uImg) {
            u32 rc = VideoStream_slotRefField(s, i);
            if (rc > 0u)
                VideoStream_setSlotRefField(s, i, rc - 1u);

            pthread_cond_signal(VideoStream_condPtr(s));
            break;
        }
    }
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

bool VideoStream_acquireMediaFrame(VideoStream *s, MediaFrame *outFrame, u64 *outSeq)
{
    if (!s || !outFrame)
        return false;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (!VideoStream_hasFrameField(s)) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return false;
    }

    u32 slot = VideoStream_frontSlotField(s);
    if (VideoStream_slotIsBackingField(s, slot)) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return false;
    }

    MediaFrame frame = VideoStream_mediaSlotField(s, slot);
    u64 seq = VideoStream_slotSeqField(s, slot);
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (!MediaFrame_isValid(&frame))
        return false;

    *outFrame = frame;
    if (outSeq)
        *outSeq = seq;

    return true;
}

;;GETTER
bool VideoStream_isPlaying(const VideoStream *s)
{
    if (!s)
        return false;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool p = VideoStream_playingField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return p;
}

;;GETTER
bool VideoStream_isUsingBacking(const VideoStream *s)
{
    if (!s)
        return false;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool b = VideoStream_usingBackingField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return b;
}

;;GETTER
bool VideoStream_hasFrame(const VideoStream *s)
{
    if (!s)
        return false;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool hf = VideoStream_hasFrameField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return hf;
}

;;GETTER
bool VideoStream_hasPendingWork(const VideoStream *s)
{
    if (!s)
        return false;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool active = VideoStream_playingField(mut) || VideoStream_hasPendingSeekField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return active;
}

;;GETTER
u64 VideoStream_frontSeq(const VideoStream *s)
{
    if (!s)
        return 0u;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 seq = VideoStream_frontSeqField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return seq;
}

;;GETTER
u64 VideoStream_positionUs(const VideoStream *s)
{
    if (!s)
        return 0u;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 pos = VideoStream_positionField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return pos;
}

;;GETTER
u64 VideoStream_durationUs(const VideoStream *s)
{
    if (!s)
        return 0u;

    return VideoStream_durationField(s);
}

;;GETTER
f32 VideoStream_progress(const VideoStream *s)
{
    if (!s)
        return 0.0f;

    u64 dur = VideoStream_durationUs(s);
    if (dur == 0u)
        return 0.0f;

    u64 pos = VideoStream_positionUs(s);
    if (pos >= dur)
        return 1.0f;

    return (f32) ((d64) pos / (d64) dur);
}

;;GETTER
VideoStreamInfo VideoStream_streamInfo(const VideoStream *s)
{
    return VideoStream_infoField(s);
}

;;GETTER
u64 VideoStream_fastForwardFrames(const VideoStream *s)
{
    if (!s)
        return 0u;

    VideoStream *mut = (VideoStream*) s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 ff = VideoStream_ffFramesField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return ff;
}
