#ifndef DATAMOSH_STREAM_VIDEO_STREAM_INTERNAL_H
#define DATAMOSH_STREAM_VIDEO_STREAM_INTERNAL_H

/**
 * stream/video_stream_internal.h -- private double-buffered VideoStream layout
 * pairing isolated MediaPool/MediaArena fallback slots (plus one private
 * decode-ahead staging arena) with zero-copy hardware GraphicsBackingImage
 * slots, anchored monotonic clock pacing, and a dedicated background decode thread.
 */

#include "vex.h"
#include "stream/video_stream.h"

#include <pthread.h>

#define VIDEO_STREAM_SLOT_COUNT        2u
#define VIDEO_STREAM_POOL_BYTES        (6u * 1024u * 1024u)
#define VIDEO_STREAM_CATCHUP_LIMIT     8u
#define VIDEO_STREAM_FF_WINDOW_US      1500000ULL
#define VIDEO_STREAM_FF_MAX_FRAMES     48u
#define VIDEO_STREAM_FF_PUBLISH_STRIDE 4u
#define VIDEO_STREAM_JOIN_TIMEOUT_US   2000000ULL
#define VIDEO_STREAM_MAX_SLEEP_US      50000ULL
#define VIDEO_STREAM_FLIP_EARLY_US     500ULL

/**
 * Internal state for VideoStream.
 *
 * MediaPool *mediaPool                    - owned standalone guard-paged media pool
 * MediaArena *mediaArenas[2]              - owned double-buffered published CPU arenas
 * MediaArena *stagingArena                - owned private decode-ahead CPU arena (decode thread only)
 * VideoDecoder *decoder                   - owned active backend video decoder
 * VideoStreamInfo info                    - cached stream metadata
 * Graphics *graphics                      - borrowed Graphics context
 * ImageArena *uploadArena                 - borrowed ImageArena for CPU fallback upload
 * GraphicsBackingImage backingSlots[2]    - double-buffered zero-copy backing frames
 * GraphicsImage uploadSlots[2]            - double-buffered fallback GPU upload frames
 * MediaFrame mediaSlots[2]                - double-buffered CPU MediaFrame descriptors
 * GraphicsBackingImage stagedBacking      - private pre-decoded zero-copy next frame
 * MediaFrame stagedMedia                  - private pre-decoded CPU next frame
 * u64 stagedPtsUs                         - exact container PTS of pre-decoded frame
 * bool hasStaged                          - true when a look-ahead frame is ready to flip
 * bool stagedIsBacking                    - true when staged frame is a GraphicsBackingImage
 * bool slotIsBacking[2]                   - true when slot holds a GraphicsBackingImage
 * u64 slotSeq[2]                          - sequence stamp stored in each slot
 * u64 slotUploadedSeq[2]                  - last sequence uploaded into uploadSlots[i]
 * u32 slotRefCount[2]                     - consumer pin counts protecting live slots
 * u32 frontSlot                           - index (0 or 1) of newest published frame
 * u64 frontSeq                            - monotonic published frame counter
 * bool hasFrame                           - true once at least one frame decoded
 * bool usingBacking                       - true when hardware zero-copy backing is active
 * VideoStreamFrameReadyFn onFrameReadyCb  - optional frame-flip notification callback
 * any onFrameReadyUd                      - caller context forwarded to onFrameReadyCb
 * thread decodeThread                     - dedicated background decode thread handle
 * vthread gpuThread                       - per-video GPU lane for shader/fence handoff
 * Timer *timer                            - owned vexspoke Timer (thread + Clock) synced to video fps/rate
 * pthread_mutex_t lock                    - guards playback clock, seek, and slot handoff
 * pthread_cond_t cond                     - wakes decode thread on play/seek/stop/release
 * bool threadRunning                      - true while decodeThread has been spawned
 * bool threadExited                       - true once decodeThread finished cleanup
 * bool stopRequested                      - true during bounded shutdown
 * bool playing                            - true while playback clock advances
 * bool loop                               - true to wrap to 0 at end of stream
 * f32 rate                                - playback speed multiplier
 * u64 clockAnchorWallUs                   - monotonic wall timestamp when clock was anchored
 * u64 clockAnchorPtsUs                    - stream PTS corresponding to clockAnchorWallUs
 * u64 positionUs                          - playback clock in microseconds
 * u64 durationUs                          - stream duration in microseconds
 * u64 lastDecodedPtsUs                    - PTS of most recently published frame
 * bool hasPendingSeek                     - true when a coalesced seek target is queued
 * u64 pendingSeekUs                       - latest coalesced seek target in microseconds
 * u64 fastForwardFrames                   - count of frames decoded via fast-forward scrub
 */
struct VideoStream {
    MediaPool *mediaPool;
    MediaArena *mediaArenas[VIDEO_STREAM_SLOT_COUNT];
    MediaArena *stagingArena;
    VideoDecoder *decoder;
    VideoStreamInfo info;
    Graphics *graphics;
    ImageArena *uploadArena;
    GraphicsBackingImage backingSlots[VIDEO_STREAM_SLOT_COUNT];
    GraphicsImage uploadSlots[VIDEO_STREAM_SLOT_COUNT];
    MediaFrame mediaSlots[VIDEO_STREAM_SLOT_COUNT];
    GraphicsBackingImage stagedBacking;
    MediaFrame stagedMedia;
    u64 stagedPtsUs;
    bool hasStaged;
    bool stagedIsBacking;
    bool slotIsBacking[VIDEO_STREAM_SLOT_COUNT];
    u64 slotSeq[VIDEO_STREAM_SLOT_COUNT];
    u64 slotUploadedSeq[VIDEO_STREAM_SLOT_COUNT];
    u32 slotRefCount[VIDEO_STREAM_SLOT_COUNT];
    u32 frontSlot;
    u64 frontSeq;
    bool hasFrame;
    bool usingBacking;
    VideoStreamFrameReadyFn onFrameReadyCb;
    any onFrameReadyUd;
    thread decodeThread;
    vthread gpuThread;
    Timer *timer;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool threadRunning;
    bool threadExited;
    bool stopRequested;
    bool playing;
    bool demandVisible;
    bool loop;
    f32 rate;
    u64 clockAnchorWallUs;
    u64 clockAnchorPtsUs;
    u64 positionUs;
    u64 durationUs;
    u64 lastDecodedPtsUs;
    bool hasPendingSeek;
    u64 pendingSeekUs;
    u64 fastForwardFrames;
};

#endif
