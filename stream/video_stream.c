#include "vex.h"
#include "re/type/re_type.h"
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
 * Dedicated per-video background decode, anchored real-time playback pacing,
 * 1-frame look-ahead pre-decoding, and coalesced fast-forward scrub stream
 * owned by datamosh. Runs off the UI/Frame thread so window rendering never
 * stalls on decoding or seeking, and notifies the host window on exact-PTS
 * frame flips to eliminate polling beat judder.
 *
 * When bound to a direct-surface Graphics context and a backing-capable
 * VideoDecoder (such as Apple AVFoundation IOSurface + Metal), decoded frames
 * flow directly into double-buffered GraphicsBackingImage slots with zero CPU
 * pixel copies. Synthetic and software streams fall back cleanly to isolated
 * MediaArenas inside MediaPool (2 published + 1 private decode-ahead staging
 * arena swapped by pointer with zero memcpy) with on-demand upload to the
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
 * private  const bytes VIDEO_STREAM_POOL_BYTES         initial MediaPool size (6 MiB)
 * private  const u32   VIDEO_STREAM_CATCHUP_LIMIT      max catchup frames per tick (8)
 * private  const u64   VIDEO_STREAM_FF_WINDOW_US       fast-forward scrub window (1.5s)
 * private  const u32   VIDEO_STREAM_FF_MAX_FRAMES      max fast-forward burst frames (48)
 * private  const u64   VIDEO_STREAM_JOIN_TIMEOUT_US    bounded shutdown wait (2s)
 * private  const u64   VIDEO_STREAM_MAX_SLEEP_US       max single timedwait slice (50ms)
 * private  const u64   VIDEO_STREAM_FLIP_EARLY_US      exact-PTS early flip window (0.5ms)
 *
 * --CONSTRUCTORS-------------------------
 * public   VideoStream_0                               allocates stream + MediaPool
 *
 * --FUNCTIONS----------------------------
 * public   VideoStream_destroy                         bounded stop + full resource release
 * public   VideoStream_setOnFrameReady                 registers frame-flip wake callback
 * public   VideoStream_bindGraphics                    binds Graphics + fallback ImageArena
 * public   VideoStream_openDecoder/openFile/Synthetic  installs decoder + starts thread
 * public   VideoStream_play/pause/togglePlay/seekUs    transport + coalesced scrub controls
 * public   VideoStream_swapImage                       atomic unpin-prev + pin-newest swap
 * public   VideoStream_tryAcquireImage/acquireImage    pins newest universal Image slot
 * public   VideoStream_releaseImage                    unpins slot for background recycling
 * public   VideoStream_acquireMediaFrame               acquires CPU MediaFrame descriptor
 * private  videoStreamDecodeLoop                       look-ahead exact-PTS decode thread
 * private  streamFastForward                           sequential scrub decode burst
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
static MediaPool VideoStream_poolField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { MediaPool empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).mediaPool;
}

;;SETTER
static fn VideoStream_setPoolField(VideoStream s, MediaPool p)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).mediaPool = p;
}

;;GETTER
private MediaArena VideoStream_arenaSlot(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT) {
        MediaArena empty;
        empty.id = 0u;
        empty.pointer = nullptr;
        return empty;
    }

    return (*x).mediaArenas[slot];
}

;;SETTER
static fn VideoStream_setArenaSlot(VideoStream s, u32 slot, MediaArena a)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).mediaArenas[slot] = a;
}

;;GETTER
static MediaArena VideoStream_stagingArenaField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { MediaArena empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).stagingArena;
}

;;SETTER
static fn VideoStream_setStagingArenaField(VideoStream s, MediaArena a)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stagingArena = a;
}

;;GETTER
static VideoDecoder VideoStream_decoderField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { VideoDecoder empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).decoder;
}

;;SETTER
static fn VideoStream_setDecoderField(VideoStream s, VideoDecoder d)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).decoder = d;
}

;;GETTER
static VideoStreamInfo VideoStream_infoField(VideoStream s)
{
    VideoStreamInfo empty;
    memset(&empty, 0, sizeof(VideoStreamInfo));
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return empty;

    return (*x).info;
}

;;SETTER
static fn VideoStream_setInfoField(VideoStream s, VideoStreamInfo info)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).info = info;
}

;;GETTER
static Graphics VideoStream_graphicsField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { Graphics empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).graphics;
}

;;SETTER
static fn VideoStream_setGraphicsField(VideoStream s, Graphics g)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).graphics = g;
}

;;GETTER
static ImageArena VideoStream_uploadArenaField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { ImageArena empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).uploadArena;
}

;;SETTER
static fn VideoStream_setUploadArenaField(VideoStream s, ImageArena a)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).uploadArena = a;
}

;;GETTER
static GraphicsBackingImage *VideoStream_backingSlotMut(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*x).backingSlots[slot];
}

;;GETTER
static const GraphicsBackingImage *VideoStream_backingSlotConst(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*x).backingSlots[slot];
}

;;SETTER
static fn VideoStream_setBackingSlot(VideoStream s, u32 slot, GraphicsBackingImage img)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).backingSlots[slot] = img;
}

;;GETTER
static GraphicsImage *VideoStream_uploadSlotMut(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*x).uploadSlots[slot];
}

;;GETTER
static const GraphicsImage *VideoStream_uploadSlotConst(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return nullptr;

    return &(*x).uploadSlots[slot];
}

;;SETTER
static fn VideoStream_setUploadSlot(VideoStream s, u32 slot, GraphicsImage img)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).uploadSlots[slot] = img;
}

;;GETTER
static MediaFrame VideoStream_mediaSlotField(VideoStream s, u32 slot)
{
    MediaFrame empty;
    memset(&empty, 0, sizeof(MediaFrame));
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return empty;

    return (*x).mediaSlots[slot];
}

;;SETTER
static fn VideoStream_setMediaSlotField(VideoStream s, u32 slot, MediaFrame f)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).mediaSlots[slot] = f;
}

;;GETTER
static GraphicsBackingImage *VideoStream_stagedBackingMut(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).stagedBacking;
}

;;SETTER
static fn VideoStream_setStagedBackingField(VideoStream s, GraphicsBackingImage img)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stagedBacking = img;
}

;;GETTER
static MediaFrame VideoStream_stagedMediaField(VideoStream s)
{
    MediaFrame empty;
    memset(&empty, 0, sizeof(MediaFrame));
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return empty;

    return (*x).stagedMedia;
}

;;SETTER
static fn VideoStream_setStagedMediaField(VideoStream s, MediaFrame f)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stagedMedia = f;
}

;;GETTER
static u64 VideoStream_stagedPtsField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).stagedPtsUs;
}

;;SETTER
static fn VideoStream_setStagedPtsField(VideoStream s, u64 ptsUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stagedPtsUs = ptsUs;
}

;;GETTER
static bool VideoStream_hasStagedField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).hasStaged;
}

;;SETTER
static fn VideoStream_setHasStagedField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).hasStaged = v;
}

;;GETTER
static bool VideoStream_stagedIsBackingField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).stagedIsBacking;
}

;;SETTER
static fn VideoStream_setStagedIsBackingField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stagedIsBacking = v;
}

;;GETTER
static bool VideoStream_slotIsBackingField(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return false;

    return (*x).slotIsBacking[slot];
}

;;SETTER
static fn VideoStream_setSlotIsBackingField(VideoStream s, u32 slot, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).slotIsBacking[slot] = v;
}

;;GETTER
static u64 VideoStream_slotSeqField(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*x).slotSeq[slot];
}

;;SETTER
static fn VideoStream_setSlotSeqField(VideoStream s, u32 slot, u64 seq)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).slotSeq[slot] = seq;
}

;;GETTER
static u64 VideoStream_slotUploadedSeqField(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*x).slotUploadedSeq[slot];
}

;;SETTER
static fn VideoStream_setSlotUploadedSeqField(VideoStream s, u32 slot, u64 seq)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).slotUploadedSeq[slot] = seq;
}

;;GETTER
static u32 VideoStream_slotRefField(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return 0u;

    return (*x).slotRefCount[slot];
}

;;SETTER
static fn VideoStream_setSlotRefField(VideoStream s, u32 slot, u32 rc)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return;

    (*x).slotRefCount[slot] = rc;
}

;;GETTER
static u32 VideoStream_frontSlotField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).frontSlot;
}

;;SETTER
static fn VideoStream_setFrontSlotField(VideoStream s, u32 slot)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).frontSlot = slot & 1u;
}

;;GETTER
static u64 VideoStream_frontSeqField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).frontSeq;
}

;;SETTER
static fn VideoStream_setFrontSeqField(VideoStream s, u64 seq)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).frontSeq = seq;
}

;;GETTER
static bool VideoStream_hasFrameField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).hasFrame;
}

;;SETTER
static fn VideoStream_setHasFrameField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).hasFrame = v;
}

;;GETTER
static bool VideoStream_usingBackingField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).usingBacking;
}

;;SETTER
static fn VideoStream_setUsingBackingField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).usingBacking = v;
}

;;GETTER
static VideoStreamFrameReadyFn VideoStream_onFrameReadyCbField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).onFrameReadyCb;
}

;;GETTER
static any VideoStream_onFrameReadyUdField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).onFrameReadyUd;
}

;;SETTER
static fn VideoStream_setOnFrameReadyFields(VideoStream s, VideoStreamFrameReadyFn cb, any ud)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).onFrameReadyCb = cb;
    (*x).onFrameReadyUd = ud;
}

;;GETTER
static thread *VideoStream_threadPtr(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).decodeThread;
}

;;GETTER
static pthread_mutex_t *VideoStream_lockPtr(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).lock;
}

;;GETTER
static pthread_cond_t *VideoStream_condPtr(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).cond;
}

;;GETTER
static bool VideoStream_threadRunningField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).threadRunning;
}

;;SETTER
static fn VideoStream_setThreadRunningField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).threadRunning = v;
}

;;GETTER
static bool VideoStream_threadExitedField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return true;

    return (*x).threadExited;
}

;;SETTER
static fn VideoStream_setThreadExitedField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).threadExited = v;
}

;;GETTER
static bool VideoStream_stopRequestedField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return true;

    return (*x).stopRequested;
}

;;SETTER
static fn VideoStream_setStopRequestedField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).stopRequested = v;
}

;;GETTER
static bool VideoStream_demandField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return true;

    return (*x).demandVisible;
}

;;SETTER
static fn VideoStream_setDemandField(VideoStream s, bool visible)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).demandVisible = visible;
}

;;GETTER
static bool VideoStream_playingField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).playing;
}

;;SETTER
static fn VideoStream_setPlayingField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).playing = v;
}

;;GETTER
static bool VideoStream_loopField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).loop;
}

;;SETTER
static fn VideoStream_setLoopField(VideoStream s, bool v)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).loop = v;
}

;;GETTER
static f32 VideoStream_rateField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 1.0f;

    return (*x).rate;
}

;;SETTER
static fn VideoStream_setRateField(VideoStream s, f32 rate)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).rate = rate;
}

;;GETTER
static u64 VideoStream_anchorWallField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).clockAnchorWallUs;
}

;;GETTER
static u64 VideoStream_anchorPtsField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).clockAnchorPtsUs;
}

;;SETTER
static fn VideoStream_setAnchorFields(VideoStream s, u64 wallUs, u64 ptsUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).clockAnchorWallUs = wallUs;
    (*x).clockAnchorPtsUs = ptsUs;
}

;;GETTER
static u64 VideoStream_positionField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).positionUs;
}

;;SETTER
static fn VideoStream_setPositionField(VideoStream s, u64 posUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).positionUs = posUs;
}

;;GETTER
static u64 VideoStream_durationField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).durationUs;
}

;;SETTER
static fn VideoStream_setDurationField(VideoStream s, u64 durUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).durationUs = durUs;
}

;;GETTER
static u64 VideoStream_lastPtsField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).lastDecodedPtsUs;
}

;;SETTER
static fn VideoStream_setLastPtsField(VideoStream s, u64 ptsUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).lastDecodedPtsUs = ptsUs;
}

;;GETTER
static bool VideoStream_hasPendingSeekField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).hasPendingSeek;
}

;;GETTER
static u64 VideoStream_pendingSeekField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).pendingSeekUs;
}

;;SETTER
static fn VideoStream_setPendingSeekField(VideoStream s, bool pending, u64 targetUs)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).hasPendingSeek = pending;
    (*x).pendingSeekUs = targetUs;
}

;;GETTER
static u64 VideoStream_ffFramesField(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).fastForwardFrames;
}

;;SETTER
static fn VideoStream_setFfFramesField(VideoStream s, u64 count)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).fastForwardFrames = count;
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

static u64 streamLivePositionLocked(VideoStream s, u64 nowUs)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    if (!VideoStream_playingField(s))
        return VideoStream_positionField(s);

    u64 anchorWall = VideoStream_anchorWallField(s);
    u64 anchorPts = VideoStream_anchorPtsField(s);
    f32 rate = VideoStream_rateField(s);
    u64 elapsedWall = nowUs >= anchorWall ? (nowUs - anchorWall) : 0u;
    u64 posUs = anchorPts + (u64) ((d64) elapsedWall * (d64) rate);
    u64 durUs = VideoStream_durationField(s);
    if (durUs > 0u && posUs > durUs && !VideoStream_loopField(s))
        posUs = durUs;

    return posUs;
}

static bool streamCanUseBacking(Graphics g, VideoDecoder dec)
{
    if (!g.pointer || g.pointer == FREED || !dec.pointer || dec.pointer == FREED)
        return false;

    return Graphics_supportsDirectSurface(g) && VideoDecoder_supportsBacking(dec);
}

static fn streamClearStaged(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    GraphicsBackingImage *sb = VideoStream_stagedBackingMut(s);
    if (sb && GraphicsBackingImage_isValid(sb))
        GraphicsBackingImage_destroy(sb);

    MediaFrame empty;
    memset(&empty, 0, sizeof(MediaFrame));
    VideoStream_setStagedMediaField(s, empty);
    VideoStream_setStagedPtsField(s, 0u);
    VideoStream_setStagedIsBackingField(s, false);
    VideoStream_setHasStagedField(s, false);
}

static fn streamReleaseBackingSlots(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    streamClearStaged(s);
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        GraphicsBackingImage *b = VideoStream_backingSlotMut(s, i);
        if (b && GraphicsBackingImage_isValid(b))
            GraphicsBackingImage_destroy(b);

        VideoStream_setSlotIsBackingField(s, i, false);
    }
}

static fn streamReleaseUploadSlots(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    ImageArena arena = VideoStream_uploadArenaField(s);
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        const GraphicsImage *u = VideoStream_uploadSlotConst(s, i);
        if (u && GraphicsImage_isValid(u) && arena.pointer && arena.pointer != FREED)
            ImageArena_free(arena, GraphicsImage_data(u));

        VideoStream_setUploadSlot(s, i, GraphicsImage());
        VideoStream_setSlotUploadedSeqField(s, i, 0u);
    }
}

static bool streamEnsureMediaCapacity(VideoStream s, MediaPixelFormat fmt, u32 width, u32 height)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    bytes needFrame = MediaPixelFormat_frameBytes(fmt, width, height, nullptr);
    bytes wantCap = needFrame * 3u + 1024u * 1024u;
    if (wantCap < VIDEO_STREAM_POOL_BYTES)
        wantCap = VIDEO_STREAM_POOL_BYTES;

    MediaPool pool = VideoStream_poolField(s);
    MediaArena a0 = VideoStream_arenaSlot(s, 0u);
    MediaArena a1 = VideoStream_arenaSlot(s, 1u);
    MediaArena aStage = VideoStream_stagingArenaField(s);
    if (pool.pointer && pool.pointer != FREED && a0.pointer && a0.pointer != FREED && a1.pointer && a1.pointer != FREED && aStage.pointer && aStage.pointer != FREED &&
        MediaArena_capacityBytes(a0) >= needFrame &&
        MediaArena_capacityBytes(a1) >= needFrame &&
        MediaArena_capacityBytes(aStage) >= needFrame) {
        return true;
    }

    MediaPool nextPool = MediaPool(wantCap);
    if (!nextPool.pointer || nextPool.pointer == FREED)
        return false;

    bytes sliceCap = (MediaPool_capacityBytes(nextPool) / 3u) & ~(bytes) (MEDIA_POOL_ALIGN - 1u);
    MediaArena nextA0 = MediaArena(nextPool, sliceCap);
    MediaArena nextA1 = MediaArena(nextPool, sliceCap);
    MediaArena nextStage = MediaArena(nextPool, sliceCap);
    if (!nextA0.pointer || nextA0.pointer == FREED || !nextA1.pointer || nextA1.pointer == FREED || !nextStage.pointer || nextStage.pointer == FREED) {
        MediaArena_destroy(&nextA0);
        MediaArena_destroy(&nextA1);
        MediaArena_destroy(&nextStage);
        MediaPool_destroy(&nextPool);
        return false;
    }

    MediaFrame emptyFrame;
    memset(&emptyFrame, 0, sizeof(MediaFrame));
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++)
        VideoStream_setMediaSlotField(s, i, emptyFrame);

    VideoStream_setStagedMediaField(s, emptyFrame);
    VideoStream_setHasFrameField(s, false);

    if (a0.pointer && a0.pointer != FREED)
        MediaArena_destroy(&a0);

    if (a1.pointer && a1.pointer != FREED)
        MediaArena_destroy(&a1);

    if (aStage.pointer && aStage.pointer != FREED)
        MediaArena_destroy(&aStage);

    if (pool.pointer && pool.pointer != FREED)
        MediaPool_destroy(&pool);

    VideoStream_setPoolField(s, nextPool);
    VideoStream_setArenaSlot(s, 0u, nextA0);
    VideoStream_setArenaSlot(s, 1u, nextA1);
    VideoStream_setStagingArenaField(s, nextStage);
    return true;
}

static bool streamSelectWriteSlotLocked(VideoStream s, u32 *outSlot)
{
    if (!s.pointer || s.pointer == FREED || !outSlot)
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

static bool streamUploadSlotLocked(VideoStream s, u32 slot)
{
    if (!s.pointer || s.pointer == FREED || slot >= VIDEO_STREAM_SLOT_COUNT)
        return false;

    Graphics g = VideoStream_graphicsField(s);
    ImageArena arena = VideoStream_uploadArenaField(s);
    if (!g.pointer || g.pointer == FREED || !arena.pointer || arena.pointer == FREED)
        return false;

    MediaFrame frame = VideoStream_mediaSlotField(s, slot);
    if (!MediaFrame_isValid(&frame) || !MediaPool_contains(VideoStream_poolField(s), frame.data))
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

    ImagePool pool = ImageArena_pool(arena);
    if (!pool.pointer || pool.pointer == FREED)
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

static fn streamNotifyFrameReady(VideoStreamFrameReadyFn cb, any ud)
{
    if (cb)
        cb(ud);
}

static bool streamPublishBacking(VideoStream s, GraphicsBackingImage backing, u64 ptsUs)
{
    if (!s.pointer || s.pointer == FREED || !GraphicsBackingImage_isValid(&backing))
        return false;

    GraphicsBackingImage stale = GraphicsBackingImage();
    VideoStreamFrameReadyFn cb = nullptr;
    any ud = nullptr;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    u32 slot = 0u;
    if (!streamSelectWriteSlotLocked(s, &slot)) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        GraphicsBackingImage_destroy(&backing);
        return false;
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
    cb = VideoStream_onFrameReadyCbField(s);
    ud = VideoStream_onFrameReadyUdField(s);
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (GraphicsBackingImage_isValid(&stale))
        GraphicsBackingImage_destroy(&stale);

    streamNotifyFrameReady(cb, ud);
    return true;
}

static bool streamPublishStagedMedia(VideoStream s, MediaFrame frame)
{
    if (!s.pointer || s.pointer == FREED || !MediaFrame_isValid(&frame))
        return false;

    VideoStreamFrameReadyFn cb = nullptr;
    any ud = nullptr;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    u32 slot = 0u;
    if (!streamSelectWriteSlotLocked(s, &slot)) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return false;
    }

    MediaArena oldSlotArena = VideoStream_arenaSlot(s, slot);
    MediaArena readyStageArena = VideoStream_stagingArenaField(s);
    VideoStream_setArenaSlot(s, slot, readyStageArena);
    VideoStream_setStagingArenaField(s, oldSlotArena);

    u64 nextSeq = VideoStream_frontSeqField(s) + 1u;
    VideoStream_setMediaSlotField(s, slot, frame);
    VideoStream_setSlotIsBackingField(s, slot, false);
    VideoStream_setSlotSeqField(s, slot, nextSeq);
    VideoStream_setFrontSlotField(s, slot);
    VideoStream_setFrontSeqField(s, nextSeq);
    VideoStream_setLastPtsField(s, frame.ptsUs);
    VideoStream_setHasFrameField(s, true);
    VideoStream_setUsingBackingField(s, false);
    cb = VideoStream_onFrameReadyCbField(s);
    ud = VideoStream_onFrameReadyUdField(s);
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    streamNotifyFrameReady(cb, ud);
    return true;
}

static bool streamDecodeToStaging(VideoStream s, VideoDecoder dec, Graphics g,
                                  bool useBacking,
                                  GraphicsBackingImage *outBacking, MediaFrame *outMedia,
                                  u64 *outPtsUs)
{
    if (!s.pointer || s.pointer == FREED || !dec.pointer || dec.pointer == FREED)
        return false;

    if (useBacking && g.pointer && g.pointer != FREED) {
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

    MediaArena stage = VideoStream_stagingArenaField(s);
    if (!stage.pointer || stage.pointer == FREED)
        return false;

    MediaArena_reset(stage);
    MediaFrame frame;
    memset(&frame, 0, sizeof(MediaFrame));
    if (!VideoDecoder_readFrame(dec, stage, &frame))
        return false;

    if (outMedia)
        *outMedia = frame;

    if (outPtsUs)
        *outPtsUs = frame.ptsUs;

    return true;
}

static bool streamFastForward(VideoStream s, VideoDecoder dec, Graphics g,
                              bool useBacking, u64 targetUs, u64 stepUs)
{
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
        if (!streamDecodeToStaging(s, dec, g, useBacking, &nextBacking, &nextMedia, &ptsUs))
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
                (discard) streamPublishBacking(s, lastBacking, lastPts);
                lastBacking = GraphicsBackingImage();
                gotGood = false;
            } else {
                (discard) streamPublishStagedMedia(s, lastMedia);
                gotGood = false;
            }
        }
    }

    if (ffDecoded > 0u) {
        pthread_mutex_lock(VideoStream_lockPtr(s));
        VideoStream_setFfFramesField(s, VideoStream_ffFramesField(s) + ffDecoded);
        pthread_mutex_unlock(VideoStream_lockPtr(s));
    }

    if (gotGood) {
        if (useBacking)
            (discard) streamPublishBacking(s, lastBacking, lastPts);
        else
            (discard) streamPublishStagedMedia(s, lastMedia);
    }
    return ffDecoded > 0u;
}

static bool streamFlipStaged(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED || !VideoStream_hasStagedField(s))
        return false;

    bool ok = false;
    if (VideoStream_stagedIsBackingField(s)) {
        GraphicsBackingImage *sb = VideoStream_stagedBackingMut(s);
        GraphicsBackingImage moveImg = *sb;
        VideoStream_setStagedBackingField(s, GraphicsBackingImage());
        VideoStream_setHasStagedField(s, false);
        VideoStream_setStagedIsBackingField(s, false);
        ok = streamPublishBacking(s, moveImg, VideoStream_stagedPtsField(s));
    } else {
        MediaFrame mf = VideoStream_stagedMediaField(s);
        VideoStream_setHasStagedField(s, false);
        ok = streamPublishStagedMedia(s, mf);
    }
    return ok;
}

static any videoStreamDecodeLoop(any arg)
{
    if (!arg)
        return nullptr;
    VideoStream s;
    s.id = TYPE_BYTE_ARRAY;
    s.pointer = (VideoStreamData*) arg;

    for (;;) {
        pthread_mutex_lock(VideoStream_lockPtr(s));
        for (;;) {
            if (VideoStream_stopRequestedField(s)) {
                VideoStream_setThreadExitedField(s, true);
                pthread_cond_broadcast(VideoStream_condPtr(s));
                pthread_mutex_unlock(VideoStream_lockPtr(s));
                streamClearStaged(s);
                return nullptr;
            }
            bool hasWork = VideoStream_hasPendingSeekField(s) ||
                           (VideoStream_playingField(s) &&
                            VideoStream_demandField(s) &&
                            VideoStream_decoderField(s).pointer != nullptr);
            if (hasWork)
                break;

            pthread_cond_wait(VideoStream_condPtr(s), VideoStream_lockPtr(s));
        }

        VideoDecoder dec = VideoStream_decoderField(s);
        Graphics g = VideoStream_graphicsField(s);
        bool useBacking = streamCanUseBacking(g, dec);
        bool doSeek = VideoStream_hasPendingSeekField(s);
        u64 seekTarget = VideoStream_pendingSeekField(s);
        if (doSeek)
            VideoStream_setPendingSeekField(s, false, 0u);

        bool playing = VideoStream_playingField(s);
        bool loop = VideoStream_loopField(s);
        u64 durUs = VideoStream_durationField(s);
        u64 stepUs = streamFrameStepUs(VideoStream_infoField(s));
        u64 lastPts = VideoStream_lastPtsField(s);
        bool hasFrame = VideoStream_hasFrameField(s);
        pthread_mutex_unlock(VideoStream_lockPtr(s));

        if (!dec.pointer || dec.pointer == FREED)
            continue;

        if (doSeek) {
            streamClearStaged(s);
            bool canFastForward = hasFrame &&
                                  seekTarget > lastPts &&
                                  (seekTarget - lastPts) <= VIDEO_STREAM_FF_WINDOW_US &&
                                  (seekTarget - lastPts) <= stepUs * (u64) VIDEO_STREAM_FF_MAX_FRAMES;
            bool handled = false;
            if (canFastForward)
                handled = streamFastForward(s, dec, g, useBacking, seekTarget, stepUs);

            if (!handled && VideoDecoder_seekUs(dec, seekTarget)) {
                GraphicsBackingImage backing = GraphicsBackingImage();
                MediaFrame frame;
                memset(&frame, 0, sizeof(MediaFrame));
                u64 ptsUs = 0u;
                if (streamDecodeToStaging(s, dec, g, useBacking, &backing, &frame, &ptsUs)) {
                    if (useBacking)
                        (discard) streamPublishBacking(s, backing, ptsUs);
                    else
                        (discard) streamPublishStagedMedia(s, frame);
                }
            }

            pthread_mutex_lock(VideoStream_lockPtr(s));
            u64 landedPts = VideoStream_lastPtsField(s);
            VideoStream_setPositionField(s, seekTarget);
            VideoStream_setAnchorFields(s, streamMonotonicUs(), landedPts);
            pthread_mutex_unlock(VideoStream_lockPtr(s));
            continue;
        }

        if (!playing)
            continue;

        if (VideoStream_hasStagedField(s) && VideoStream_stagedIsBackingField(s) != useBacking)
            streamClearStaged(s);

        if (!VideoStream_hasStagedField(s)) {
            GraphicsBackingImage nextBacking = GraphicsBackingImage();
            MediaFrame nextMedia;
            memset(&nextMedia, 0, sizeof(MediaFrame));
            u64 nextPts = 0u;
            bool decoded = streamDecodeToStaging(s, dec, g, useBacking,
                                                 &nextBacking, &nextMedia, &nextPts);
            if (!decoded) {
                if (loop && VideoDecoder_seekUs(dec, 0u)) {
                    decoded = streamDecodeToStaging(s, dec, g, useBacking,
                                                    &nextBacking, &nextMedia, &nextPts);
                    if (decoded) {
                        pthread_mutex_lock(VideoStream_lockPtr(s));
                        VideoStream_setPositionField(s, nextPts);
                        VideoStream_setAnchorFields(s, streamMonotonicUs(), nextPts);
                        pthread_mutex_unlock(VideoStream_lockPtr(s));
                    }
                }
                if (!decoded) {
                    VideoStreamFrameReadyFn cb = nullptr;
                    any ud = nullptr;
                    pthread_mutex_lock(VideoStream_lockPtr(s));
                    VideoStream_setPlayingField(s, false);
                    if (durUs > 0u)
                        VideoStream_setPositionField(s, durUs);
                    cb = VideoStream_onFrameReadyCbField(s);
                    ud = VideoStream_onFrameReadyUdField(s);
                    pthread_mutex_unlock(VideoStream_lockPtr(s));
                    streamNotifyFrameReady(cb, ud);
                    continue;
                }
            }

            VideoStream_setStagedBackingField(s, nextBacking);
            VideoStream_setStagedMediaField(s, nextMedia);
            VideoStream_setStagedPtsField(s, nextPts);
            VideoStream_setStagedIsBackingField(s, useBacking);
            VideoStream_setHasStagedField(s, true);
        }

        u64 nowUs = streamMonotonicUs();
        pthread_mutex_lock(VideoStream_lockPtr(s));
        bool stillPlaying = VideoStream_playingField(s) && VideoStream_demandField(s);
        bool stopNow = VideoStream_stopRequestedField(s);
        bool seekNow = VideoStream_hasPendingSeekField(s);
        f32 liveRate = VideoStream_rateField(s);
        u64 targetPosUs = streamLivePositionLocked(s, nowUs);
        VideoStream_setPositionField(s, targetPosUs);
        pthread_mutex_unlock(VideoStream_lockPtr(s));

        if (stopNow || seekNow || !stillPlaying)
            continue;

        u64 stagedPts = VideoStream_stagedPtsField(s);
        if (targetPosUs > stagedPts + stepUs * (u64) VIDEO_STREAM_CATCHUP_LIMIT) {
            streamClearStaged(s);
            if (VideoDecoder_seekUs(dec, targetPosUs)) {
                GraphicsBackingImage backing = GraphicsBackingImage();
                MediaFrame frame;
                memset(&frame, 0, sizeof(MediaFrame));
                u64 ptsUs = 0u;
                if (streamDecodeToStaging(s, dec, g, useBacking, &backing, &frame, &ptsUs)) {
                    if (useBacking)
                        (discard) streamPublishBacking(s, backing, ptsUs);
                    else
                        (discard) streamPublishStagedMedia(s, frame);

                    pthread_mutex_lock(VideoStream_lockPtr(s));
                    VideoStream_setAnchorFields(s, streamMonotonicUs(), ptsUs);
                    pthread_mutex_unlock(VideoStream_lockPtr(s));
                }
            }
            continue;
        }

        if (stagedPts <= targetPosUs + VIDEO_STREAM_FLIP_EARLY_US) {
            for (u32 skip = 0u; skip < VIDEO_STREAM_CATCHUP_LIMIT; skip++) {
                if (stagedPts + stepUs > targetPosUs)
                    break;

                GraphicsBackingImage nextBacking = GraphicsBackingImage();
                MediaFrame nextMedia;
                memset(&nextMedia, 0, sizeof(MediaFrame));
                u64 nextPts = 0u;
                if (!streamDecodeToStaging(s, dec, g, useBacking,
                                           &nextBacking, &nextMedia, &nextPts)) {
                    break;
                }
                streamClearStaged(s);
                VideoStream_setStagedBackingField(s, nextBacking);
                VideoStream_setStagedMediaField(s, nextMedia);
                VideoStream_setStagedPtsField(s, nextPts);
                VideoStream_setStagedIsBackingField(s, useBacking);
                VideoStream_setHasStagedField(s, true);
                stagedPts = nextPts;
            }

            (discard) streamFlipStaged(s);
            continue;
        }

        u64 deltaPts = stagedPts - targetPosUs;
        u64 waitUs = (u64) ((d64) deltaPts / (d64) (liveRate > 0.05f ? liveRate : 1.0f));
        if (waitUs > VIDEO_STREAM_MAX_SLEEP_US)
            waitUs = VIDEO_STREAM_MAX_SLEEP_US;

        if (waitUs < 200ULL)
            waitUs = 200ULL;

        pthread_mutex_lock(VideoStream_lockPtr(s));
        if (!VideoStream_stopRequestedField(s) &&
            !VideoStream_hasPendingSeekField(s) &&
            VideoStream_playingField(s) &&
            VideoStream_demandField(s)) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            streamTimespecAddUs(&ts, waitUs);
            pthread_cond_timedwait(VideoStream_condPtr(s), VideoStream_lockPtr(s), &ts);
        }
        pthread_mutex_unlock(VideoStream_lockPtr(s));
    }
}

static fn videoStreamStopThread(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED || !VideoStream_threadRunningField(s))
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

static bool videoStreamStartThread(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED || VideoStream_threadRunningField(s))
        return true;

    VideoStream_setStopRequestedField(s, false);
    VideoStream_setThreadExitedField(s, false);
    if (pthread_create(VideoStream_threadPtr(s), nullptr, videoStreamDecodeLoop, s.pointer) != 0)
        return false;

    VideoStream_setThreadRunningField(s, true);
    return true;
}

;;GETTER
static Timer VideoStream_timerRaw(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return Timer_zero();

    return (*x).timer;
}

;;SETTER
static fn VideoStream_setTimerField(VideoStream s, Timer t)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).timer = t;
}

;;CONSTRUCTOR
VideoStream VideoStream_0()
{
    VideoStream empty;
    empty.id = 0u;
    empty.pointer = nullptr;

    VideoStreamData *data = (VideoStreamData*) MemoryArena_alloc(Datamosh_arena(), TYPE_BYTE_ARRAY, sizeof(VideoStreamData));
    if (!data)
        return empty;

    memset(data, 0, sizeof(VideoStreamData));
    VideoStream s;
    s.id = TYPE_BYTE_ARRAY;
    s.pointer = data;

    MediaPool pool = MediaPool(VIDEO_STREAM_POOL_BYTES);
    bytes sliceCap = (pool.pointer && pool.pointer != FREED)
        ? ((MediaPool_capacityBytes(pool) / 3u) & ~(bytes) (MEDIA_POOL_ALIGN - 1u))
        : 0u;
    MediaArena emptyArena;
    emptyArena.id = 0u;
    emptyArena.pointer = nullptr;
    MediaArena a0 = (pool.pointer && pool.pointer != FREED) ? MediaArena(pool, sliceCap) : emptyArena;
    MediaArena a1 = (pool.pointer && pool.pointer != FREED) ? MediaArena(pool, sliceCap) : emptyArena;
    MediaArena aStage = (pool.pointer && pool.pointer != FREED) ? MediaArena(pool, sliceCap) : emptyArena;
    if (!pool.pointer || pool.pointer == FREED ||
        !a0.pointer || a0.pointer == FREED ||
        !a1.pointer || a1.pointer == FREED ||
        !aStage.pointer || aStage.pointer == FREED) {
        MediaArena_destroy(&a0);
        MediaArena_destroy(&a1);
        MediaArena_destroy(&aStage);
        MediaPool_destroy(&pool);
        Object_free(s);
        return empty;
    }

    pthread_mutex_init(VideoStream_lockPtr(s), nullptr);
    pthread_cond_init(VideoStream_condPtr(s), nullptr);
    VideoStream_setPoolField(s, pool);
    VideoStream_setDemandField(s, true);
    VideoStream_setArenaSlot(s, 0u, a0);
    VideoStream_setArenaSlot(s, 1u, a1);
    VideoStream_setStagingArenaField(s, aStage);
    VideoStream_setRateField(s, 1.0f);
    VideoStream_setLoopField(s, true);
    Timer t = Timer(60.0);
    if (t.pointer && t.pointer != FREED) {
        Timer_setPaused(t, true);
        VideoStream_setTimerField(s, t);
    }
    return s;
}

;;DECONSTRUCT
;;GETTER
static vthread VideoStream_gpuThreadRaw(VideoStream s)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        { vthread empty; empty.id = 0u; empty.pointer = nullptr; return empty; }

    return (*x).gpuThread;
}

;;SETTER
static fn VideoStream_setGpuThread(VideoStream s, vthread vt)
{
    VideoStreamData *x = s.pointer;

    if (!x || x == FREED)
        return;

    (*x).gpuThread = vt;
}

fn VideoStream_destroy(VideoStream *s)
{
    if (!s)
        return;

    VideoStream handle = *s;
    if (!handle.pointer || handle.pointer == FREED)
        return;

    Timer oldTimer = VideoStream_timerRaw(handle);
    if (oldTimer.pointer && oldTimer.pointer != FREED) {
        VideoStream_setTimerField(handle, Timer_zero());
        (discard) Timer_destroy(oldTimer);
    }

    vthread oldVt = VideoStream_gpuThreadRaw(handle);
    if (oldVt.pointer && oldVt.pointer != FREED) {
        vthread emptyVt;
        emptyVt.id = 0u;
        emptyVt.pointer = nullptr;
        VideoStream_setGpuThread(handle, emptyVt);
        vthread_destroy(&oldVt);
    }

    videoStreamStopThread(handle);

    VideoDecoder dec = VideoStream_decoderField(handle);
    if (dec.pointer && dec.pointer != FREED) {
        VideoDecoder_destroy(&dec);
        VideoDecoder emptyDec;
        emptyDec.id = 0u;
        emptyDec.pointer = nullptr;
        VideoStream_setDecoderField(handle, emptyDec);
    }

    streamReleaseBackingSlots(handle);
    streamReleaseUploadSlots(handle);

    MediaArena emptyArena;
    emptyArena.id = 0u;
    emptyArena.pointer = nullptr;
    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        MediaArena arena = VideoStream_arenaSlot(handle, i);
        if (arena.pointer && arena.pointer != FREED) {
            MediaArena_destroy(&arena);
            VideoStream_setArenaSlot(handle, i, emptyArena);
        }
    }

    MediaArena stage = VideoStream_stagingArenaField(handle);
    if (stage.pointer && stage.pointer != FREED) {
        MediaArena_destroy(&stage);
        VideoStream_setStagingArenaField(handle, emptyArena);
    }

    MediaPool pool = VideoStream_poolField(handle);
    if (pool.pointer && pool.pointer != FREED) {
        MediaPool_destroy(&pool);
        MediaPool emptyPool;
        emptyPool.id = 0u;
        emptyPool.pointer = nullptr;
        VideoStream_setPoolField(handle, emptyPool);
    }

    pthread_cond_destroy(VideoStream_condPtr(handle));
    pthread_mutex_destroy(VideoStream_lockPtr(handle));
    Object_free(*s);
}

fn VideoStream_setOnFrameReady(VideoStream s, VideoStreamFrameReadyFn cb, any userdata)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setOnFrameReadyFields(s, cb, userdata);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

fn VideoStream_bindGraphics(VideoStream s, Graphics g, ImageArena uploadArena)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    bool wasRunning = VideoStream_threadRunningField(s);
    if (wasRunning && VideoStream_graphicsField(s).pointer != g.pointer)
        videoStreamStopThread(s);

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_graphicsField(s).pointer != g.pointer)
        streamReleaseBackingSlots(s);

    if (VideoStream_graphicsField(s).pointer != g.pointer || VideoStream_uploadArenaField(s).pointer != uploadArena.pointer)
        streamReleaseUploadSlots(s);

    VideoStream_setGraphicsField(s, g);
    VideoStream_setUploadArenaField(s, uploadArena);
    VideoDecoder dec = VideoStream_decoderField(s);
    VideoStream_setUsingBackingField(s, streamCanUseBacking(g, dec));
    pthread_mutex_unlock(VideoStream_lockPtr(s));

    if (wasRunning && dec.pointer && dec.pointer != FREED)
        (discard) videoStreamStartThread(s);
}

bool VideoStream_openDecoder(VideoStream s, VideoDecoder decoder)
{
    if (!s.pointer || s.pointer == FREED || !decoder.pointer || decoder.pointer == FREED)
        return false;

    videoStreamStopThread(s);

    VideoStreamInfo info = VideoDecoder_streamInfo(decoder);
    if (!streamEnsureMediaCapacity(s, info.format, info.width, info.height)) {
        VideoDecoder_destroy(&decoder);
        if (VideoStream_decoderField(s).pointer && VideoStream_decoderField(s).pointer != FREED)
            (discard) videoStreamStartThread(s);
        return false;
    }

    streamReleaseBackingSlots(s);
    streamReleaseUploadSlots(s);

    VideoDecoder prev = VideoStream_decoderField(s);
    if (prev.pointer && prev.pointer != FREED)
        VideoDecoder_destroy(&prev);

    VideoStream_setDecoderField(s, decoder);
    VideoStream_setInfoField(s, info);
    Timer tm = VideoStream_timerRaw(s);
    if (tm.pointer && tm.pointer != FREED) {
        d64 hz = (info.fpsNum > 0u && info.fpsDen > 0u)
            ? ((d64) info.fpsNum / (d64) info.fpsDen)
            : 60.0;
        Timer_setRateHz(tm, hz);
        Timer_reset(tm);
        Timer_setPaused(tm, true);
    }
    VideoStream_setPositionField(s, 0u);
    VideoStream_setAnchorFields(s, streamMonotonicUs(), 0u);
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

    Graphics g = VideoStream_graphicsField(s);
    bool useBacking = streamCanUseBacking(g, decoder);
    GraphicsBackingImage backing = GraphicsBackingImage();
    MediaFrame firstFrame;
    memset(&firstFrame, 0, sizeof(MediaFrame));
    u64 ptsUs = 0u;
    if (!streamDecodeToStaging(s, decoder, g, useBacking, &backing, &firstFrame, &ptsUs)) {
        VideoDecoder_destroy(&decoder);
        VideoDecoder emptyDec;
        emptyDec.id = 0u;
        emptyDec.pointer = nullptr;
        VideoStream_setDecoderField(s, emptyDec);
        memset(&info, 0, sizeof(VideoStreamInfo));
        VideoStream_setInfoField(s, info);
        VideoStream_setDurationField(s, 0u);
        return false;
    }

    if (useBacking)
        (discard) streamPublishBacking(s, backing, ptsUs);
    else
        (discard) streamPublishStagedMedia(s, firstFrame);

    VideoStream_setPositionField(s, ptsUs);
    VideoStream_setAnchorFields(s, streamMonotonicUs(), ptsUs);
    (discard) videoStreamStartThread(s);
    return true;
}

bool VideoStream_openFile(VideoStream s, string path)
{
    if (!s.pointer || s.pointer == FREED || !path || path[0] == '\0')
        return false;

#if defined(VEX_PLATFORM_APPLE)
    VideoDecoder dec = VideoDecoder_avf(path);
    if (!dec.pointer || dec.pointer == FREED)
        return false;

    return VideoStream_openDecoder(s, dec);
#else
    (discard) path;
    return false;
#endif
}

bool VideoStream_openSynthetic(VideoStream s, u32 width, u32 height,
                               u32 fps, u32 frameCount)
{
    if (!s.pointer || s.pointer == FREED || width == 0u || height == 0u || frameCount == 0u)
        return false;

    VideoDecoder dec = VideoDecoder_synthetic(width, height, fps, frameCount);
    if (!dec.pointer || dec.pointer == FREED)
        return false;

    return VideoStream_openDecoder(s, dec);
}

fn VideoStream_play(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_decoderField(s).pointer && VideoStream_decoderField(s).pointer != FREED) {
        u64 dur = VideoStream_durationField(s);
        u64 pos = VideoStream_positionField(s);
        if (dur > 0u && pos >= dur) {
            pos = 0u;
            VideoStream_setPositionField(s, 0u);
            VideoStream_setPendingSeekField(s, true, 0u);
        }
        VideoStream_setAnchorFields(s, streamMonotonicUs(), pos);
        VideoStream_setPlayingField(s, true);
        Timer_setPaused(VideoStream_timerRaw(s), false);
        pthread_cond_signal(VideoStream_condPtr(s));
    }
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

fn VideoStream_pause(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (VideoStream_playingField(s)) {
        u64 nowUs = streamMonotonicUs();
        u64 pos = streamLivePositionLocked(s, nowUs);
        VideoStream_setPositionField(s, pos);
        VideoStream_setAnchorFields(s, nowUs, pos);
        VideoStream_setPlayingField(s, false);
        Timer_setPaused(VideoStream_timerRaw(s), true);
    }
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

fn VideoStream_togglePlay(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    if (VideoStream_isPlaying(s))
        VideoStream_pause(s);
    else
        VideoStream_play(s);
}

;;SETTER
fn VideoStream_setLoop(VideoStream s, bool loop)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    VideoStream_setLoopField(s, loop);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

;;SETTER
fn VideoStream_setRate(VideoStream s, f32 rate)
{
    if (!s.pointer || s.pointer == FREED || !isfinite(rate))
        return;

    f32 clamped = rate;
    if (clamped < 0.1f)
        clamped = 0.1f;

    if (clamped > 8.0f)
        clamped = 8.0f;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    u64 nowUs = streamMonotonicUs();
    u64 pos = streamLivePositionLocked(s, nowUs);
    VideoStream_setPositionField(s, pos);
    VideoStream_setAnchorFields(s, nowUs, pos);
    VideoStream_setRateField(s, clamped);
    Timer_setTimeScale(VideoStream_timerRaw(s), (d64) clamped);
    pthread_cond_signal(VideoStream_condPtr(s));
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

bool VideoStream_seekUs(VideoStream s, u64 targetUs)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    if (!VideoStream_decoderField(s).pointer || VideoStream_decoderField(s).pointer == FREED) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return false;
    }

    u64 dur = VideoStream_durationField(s);
    u64 clamped = targetUs;
    if (dur > 0u && clamped > dur)
        clamped = dur;

    VideoStream_setPositionField(s, clamped);
    VideoStream_setAnchorFields(s, streamMonotonicUs(), clamped);
    VideoStream_setPendingSeekField(s, true, clamped);
    pthread_cond_signal(VideoStream_condPtr(s));
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return true;
}

static fn streamReleaseImageLocked(VideoStream s, const Image *img)
{
    if (!s.pointer || s.pointer == FREED || !img)
        return;

    for (u32 i = 0u; i < VIDEO_STREAM_SLOT_COUNT; i++) {
        const Image *bImg = GraphicsBackingImage_imageConst(VideoStream_backingSlotConst(s, i));
        const Image *uImg = GraphicsImage_imageConst(VideoStream_uploadSlotConst(s, i));
        if (img == bImg || img == uImg) {
            u32 rc = VideoStream_slotRefField(s, i);
            if (rc > 0u)
                VideoStream_setSlotRefField(s, i, rc - 1u);

            return;
        }
    }
}

static const Image *streamAcquireImageLocked(VideoStream s, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED || !VideoStream_hasFrameField(s))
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

static const Image *streamSwapImageLocked(VideoStream s, const Image *prevImg, u64 *outSeq)
{
    if (!VideoStream_hasFrameField(s)) {
        streamReleaseImageLocked(s, prevImg);
        if (outSeq)
            *outSeq = 0u;

        return nullptr;
    }

    u32 front = VideoStream_frontSlotField(s);
    u64 fseq = VideoStream_slotSeqField(s, front);
    if (prevImg && outSeq && *outSeq == fseq) {
        const Image *curImg = VideoStream_slotIsBackingField(s, front)
            ? GraphicsBackingImage_imageConst(VideoStream_backingSlotConst(s, front))
            : GraphicsImage_imageConst(VideoStream_uploadSlotConst(s, front));
        if (prevImg == curImg)
            return prevImg;
    }

    streamReleaseImageLocked(s, prevImg);
    return streamAcquireImageLocked(s, outSeq);
}

const Image *VideoStream_swapImage(VideoStream s, const Image *prevImg, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED)
        return nullptr;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    const Image *nextImg = streamSwapImageLocked(s, prevImg, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return nextImg;
}

const Image *VideoStream_trySwapImage(VideoStream s, const Image *prevImg, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED)
        return nullptr;

    if (pthread_mutex_trylock(VideoStream_lockPtr(s)) != 0)
        return prevImg;

    const Image *nextImg = streamSwapImageLocked(s, prevImg, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return nextImg;
}

const Image *VideoStream_tryAcquireImage(VideoStream s, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED)
        return nullptr;

    if (pthread_mutex_trylock(VideoStream_lockPtr(s)) != 0)
        return nullptr;

    const Image *img = streamAcquireImageLocked(s, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return img;
}

const Image *VideoStream_acquireImage(VideoStream s, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED)
        return nullptr;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    const Image *img = streamAcquireImageLocked(s, outSeq);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
    return img;
}

fn VideoStream_releaseImage(VideoStream s, const Image *img)
{
    if (!s.pointer || s.pointer == FREED || !img)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    streamReleaseImageLocked(s, img);
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

bool VideoStream_acquireMediaFrame(VideoStream s, MediaFrame *outFrame, u64 *outSeq)
{
    if (!s.pointer || s.pointer == FREED || !outFrame)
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

fn VideoStream_setDemand(VideoStream s, bool visible)
{
    if (!s.pointer || s.pointer == FREED)
        return;

    pthread_mutex_lock(VideoStream_lockPtr(s));
    bool prev = VideoStream_demandField(s);
    if (prev == visible) {
        pthread_mutex_unlock(VideoStream_lockPtr(s));
        return;
    }

    VideoStream_setDemandField(s, visible);
    if (visible && VideoStream_playingField(s)) {
        u64 nowUs = streamMonotonicUs();
        u64 durUs = VideoStream_durationField(s);
        u64 livePos = streamLivePositionLocked(s, nowUs);
        if (durUs > 0u && livePos >= durUs) {
            if (VideoStream_loopField(s))
                livePos = livePos % durUs;
            else
                livePos = durUs;
        }
        u64 lastPts = VideoStream_lastPtsField(s);
        u64 stepUs = streamFrameStepUs(VideoStream_infoField(s));
        u64 diff = livePos > lastPts ? (livePos - lastPts) : (lastPts - livePos);
        if (diff > stepUs)
            VideoStream_setPendingSeekField(s, true, livePos);
        VideoStream_setPositionField(s, livePos);
        VideoStream_setAnchorFields(s, nowUs, livePos);
    }
    pthread_cond_signal(VideoStream_condPtr(s));
    pthread_mutex_unlock(VideoStream_lockPtr(s));
}

;;GETTER
bool VideoStream_hasDemand(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool d = VideoStream_demandField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return d;
}

;;GETTER
bool VideoStream_isPlaying(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool p = VideoStream_playingField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return p;
}

;;GETTER
bool VideoStream_isUsingBacking(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool b = VideoStream_usingBackingField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return b;
}

;;GETTER
bool VideoStream_hasFrame(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool hf = VideoStream_hasFrameField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return hf;
}

;;GETTER
bool VideoStream_hasPendingWork(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return false;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    bool active = VideoStream_playingField(mut) || VideoStream_hasPendingSeekField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return active;
}

;;GETTER
u64 VideoStream_frontSeq(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 seq = VideoStream_frontSeqField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return seq;
}

;;GETTER
u64 VideoStream_positionUs(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 pos = streamLivePositionLocked(mut, streamMonotonicUs());
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return pos;
}

;;GETTER
u64 VideoStream_durationUs(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    return VideoStream_durationField(s);
}

;;GETTER
f32 VideoStream_progress(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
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
VideoStreamInfo VideoStream_streamInfo(VideoStream s)
{
    return VideoStream_infoField(s);
}

;;GETTER
u64 VideoStream_fastForwardFrames(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    VideoStream mut = s;
    pthread_mutex_lock(VideoStream_lockPtr(mut));
    u64 ff = VideoStream_ffFramesField(mut);
    pthread_mutex_unlock(VideoStream_lockPtr(mut));
    return ff;
}

;;GETTER
vthread VideoStream_vthread(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED) {
        vthread empty;
        empty.id = 0u;
        empty.pointer = nullptr;
        return empty;
    }

    return VideoStream_gpuThreadRaw(s);
}

;;GETTER
u64 VideoStream_fenceValue(VideoStream s)
{
    if (!s.pointer || s.pointer == FREED)
        return 0u;

    vthread vt = VideoStream_gpuThreadRaw(s);
    if (!vt.pointer || vt.pointer == FREED)
        return 0u;

    return vthread_fenceValue(vt);
}

;;GETTER
Timer VideoStream_timer(VideoStream s)
{
    return VideoStream_timerRaw(s);
}

;;GETTER
Clock *VideoStream_clock(VideoStream s)
{
    return Timer_clock(VideoStream_timerRaw(s));
}
