#ifndef DATAMOSH_STREAM_VIDEO_STREAM_H
#define DATAMOSH_STREAM_VIDEO_STREAM_H

/**
 * stream/video_stream.h -- dedicated per-video background decode, playback
 * pacing, and coalesced fast-forward scrub stream owned by datamosh.
 *
 * Outputs universal Image currency: zero-copy GraphicsBackingImage surfaces
 * when backed by a hardware GPU driver + backing-capable decoder (e.g. macOS
 * AVFoundation IOSurface + Metal), and MediaPool/MediaArena + ImageArena
 * GraphicsImage fallback for synthetic or software streams.
 */

#include "vex.h"
#include "decode/video_decoder.h"
#include "core/vthread.h"
#include "vexspoke/time/timer.h"

;;CLASSNAME("VideoStream")

CLASS(VideoStream);

/**
 * Optional callback invoked on the background decode thread immediately after
 * a new frame flips into the front slot (e.g. to wake the UI event loop).
 * Must be lightweight and thread-safe.
 */
typedef fn (*VideoStreamFrameReadyFn)(any userdata);

/**
 * Constructs a detached VideoStream with its own isolated double-buffered
 * MediaPool and background decode thread coordinator.
 * @return owned VideoStream pointer, or nullptr on allocation failure
 */
VideoStream VideoStream_0();
#define VideoStream(...) CONSTRUCTOR_DISPATCH(VideoStream, __VA_ARGS__)

/**
 * Registers an optional thread-safe frame-ready notification callback invoked
 * whenever the decode thread publishes a new frame.
 * @param s        target VideoStream
 * @param cb       callback invoked on publish (or nullptr to clear)
 * @param userdata opaque caller context passed to cb
 */
fn VideoStream_setOnFrameReady(VideoStream s, VideoStreamFrameReadyFn cb, any userdata);

/**
 * Stops the background decode thread with a bounded wait, destroys owned
 * backing/decoder/MediaPool resources, and frees the VideoStream.
 * @param s target VideoStream
 */
fn VideoStream_destroy(VideoStream *s);

/**
 * Binds a borrowed Graphics context and optional fallback ImageArena.
 * When g supports direct hardware surfaces and the open decoder supports
 * zero-copy backing output, frames flow directly as GraphicsBackingImage.
 * Otherwise frames decode into MediaPool and upload into uploadArena.
 * @param s           target VideoStream
 * @param g           borrowed Graphics context (may be nullptr to unbind)
 * @param uploadArena borrowed ImageArena for software/synthetic GPU upload
 */
fn VideoStream_bindGraphics(VideoStream s, Graphics g, ImageArena uploadArena);

/**
 * Installs an already-constructed VideoDecoder (taking ownership), decodes
 * frame 0 immediately, and starts the dedicated background decode thread.
 * @param s       target VideoStream
 * @param decoder owned VideoDecoder to adopt (destroyed on failure too)
 * @return true when first frame decoded and stream is ready
 */
bool VideoStream_openDecoder(VideoStream s, VideoDecoder decoder);

/**
 * Opens a media file on disk using the host platform native decoder.
 * @param s    target VideoStream
 * @param path NUL-terminated filesystem path to a video file
 * @return true when file opened and first frame decoded cleanly
 */
bool VideoStream_openFile(VideoStream s, string path);

/**
 * Opens a deterministic synthetic RGBA8 test stream.
 * @param s          target VideoStream
 * @param width      frame width in pixels
 * @param height     frame height in pixels
 * @param fps        frames per second
 * @param frameCount total frames in clip
 * @return true when synthetic stream opened cleanly
 */
bool VideoStream_openSynthetic(VideoStream s, u32 width, u32 height,
                               u32 fps, u32 frameCount);

/**
 * Starts or resumes background playback.
 * @param s target VideoStream
 */
fn VideoStream_play(VideoStream s);

/**
 * Pauses background playback.
 * @param s target VideoStream
 */
fn VideoStream_pause(VideoStream s);

/**
 * Toggles between playing and paused playback states.
 * @param s target VideoStream
 */
fn VideoStream_togglePlay(VideoStream s);

/**
 * Enables or disables looping at end of stream.
 * @param s    target VideoStream
 * @param loop true to loop back to timestamp 0
 */
fn VideoStream_setLoop(VideoStream s, bool loop);

/**
 * Sets playback speed multiplier (clamped to [0.1, 8.0]).
 * @param s    target VideoStream
 * @param rate playback speed multiplier
 */
fn VideoStream_setRate(VideoStream s, f32 rate);

/**
 * Queues a non-blocking coalesced seek/scrub request in microseconds.
 * Short forward scrubs decode sequentially via fast-forward without tearing
 * down the hardware reader; backward or long jumps seek directly.
 * @param s        target VideoStream
 * @param targetUs target timestamp in microseconds
 * @return true when queued onto an open decoder
 */
bool VideoStream_seekUs(VideoStream s, u64 targetUs);

/**
 * Non-blockingly acquires and pins the newest ready universal Image pointer
 * for rendering on the consumer thread. Returns nullptr if the stream lock is
 * currently contended, no frame is decoded, or no Graphics context is bound.
 * Pair every non-null return with VideoStream_releaseImage.
 * @param s      target VideoStream
 * @param outSeq optional output for monotonic frame sequence number
 * @return pinned borrowed const Image pointer, or nullptr
 */
const Image *VideoStream_tryAcquireImage(VideoStream s, u64 *outSeq);

/**
 * Acquires and pins the newest ready universal Image pointer for rendering.
 * Pair every non-null return with VideoStream_releaseImage.
 * @param s      target VideoStream
 * @param outSeq optional output for monotonic frame sequence number
 * @return pinned borrowed const Image pointer, or nullptr
 */
const Image *VideoStream_acquireImage(VideoStream s, u64 *outSeq);

/**
 * Atomically releases prevImg (if non-null) and pins the newest ready
 * universal Image pointer in a single critical section so at most one slot is
 * ever pinned by the consumer (guaranteeing the opposite slot is always free
 * for the decode thread and never dropping frames on trylock contention).
 * If prevImg already matches the latest sequence, returns prevImg unchanged.
 * @param s       target VideoStream
 * @param prevImg previously acquired Image pointer to release, or nullptr
 * @param outSeq  optional in/out sequence stamp (read to fast-path unchanged frames)
 * @return pinned borrowed const Image pointer, or nullptr if none is ready
 */
const Image *VideoStream_swapImage(VideoStream s, const Image *prevImg, u64 *outSeq);

/**
 * Non-blocking mailbox variant of VideoStream_swapImage for latency-sensitive
 * UI threads (such as live window resize). Attempts pthread_mutex_trylock; if
 * the decode thread currently holds the lock, returns prevImg unchanged with
 * zero stall so the consumer keeps presenting its pinned frame.
 * @param s       target VideoStream
 * @param prevImg previously acquired Image pointer to release, or nullptr
 * @param outSeq  optional in/out sequence stamp (left unchanged on contention)
 * @return pinned borrowed const Image pointer, or prevImg on contention
 */
const Image *VideoStream_trySwapImage(VideoStream s, const Image *prevImg, u64 *outSeq);

/**
 * Releases a previously acquired universal Image pointer, unpinning its
 * double-buffer slot so the background decode thread may recycle it.
 * @param s   target VideoStream
 * @param img pointer returned by VideoStream_acquireImage / tryAcquireImage / swapImage
 */
fn VideoStream_releaseImage(VideoStream s, const Image *img);

/**
 * Copies the latest CPU MediaFrame descriptor for headless/software callers.
 * @param s        target VideoStream
 * @param outFrame destination MediaFrame descriptor
 * @param outSeq   optional output for monotonic frame sequence number
 * @return true when a valid CPU MediaFrame was available
 */
bool VideoStream_acquireMediaFrame(VideoStream s, MediaFrame *outFrame, u64 *outSeq);

/**
 * Controls on-demand visibility parking for the background decode thread.
 * When false, decoding parks at 0% CPU and 0% Media Engine while keeping the
 * latest IOSurface/Image slot pinned and advancing the playback clock
 * virtually in math. When true, the decode thread wakes immediately and seeks
 * to the live virtual timestamp before resuming normal playback.
 * @param s       target VideoStream
 * @param visible true when a consumer is actively presenting this video
 */
fn VideoStream_setDemand(VideoStream s, bool visible);

;;GETTER
bool VideoStream_hasDemand(VideoStream s);

;;GETTER
bool VideoStream_isPlaying(VideoStream s);
;;GETTER
bool VideoStream_isUsingBacking(VideoStream s);
;;GETTER
bool VideoStream_hasFrame(VideoStream s);
;;GETTER
bool VideoStream_hasPendingWork(VideoStream s);
;;GETTER
u64 VideoStream_frontSeq(VideoStream s);
;;GETTER
u64 VideoStream_positionUs(VideoStream s);
;;GETTER
u64 VideoStream_durationUs(VideoStream s);
;;GETTER
f32 VideoStream_progress(VideoStream s);
;;GETTER
VideoStreamInfo VideoStream_streamInfo(VideoStream s);
;;GETTER
u64 VideoStream_fastForwardFrames(VideoStream s);

;;GETTER
vthread VideoStream_vthread(VideoStream s);
;;GETTER
u64 VideoStream_fenceValue(VideoStream s);
;;GETTER
Timer VideoStream_timer(VideoStream s);
;;GETTER
Clock *VideoStream_clock(VideoStream s);

#endif
