/**
 * avf/avf_decoder_cocoa.m -- macOS AVFoundation / CoreMedia / CoreVideo
 * VideoDecoderDriver implementation for datamosh.
 */

#define Rect MacOSQuickDrawRect
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#undef Rect

#include "vex.h"
#include "avf/avf_decoder_internal.h"
#include "nio/datamosh_memory.h"

#include <math.h>
#include <string.h>

#define AVF_TRACK_LOAD_TIMEOUT_SEC 5.0
#define AVF_NON_IMAGE_SKIP_LIMIT   64u

;;PLATFORM_EXCLUSIVE("macOS")
;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: AvfDecoder (datamosh/avf/avf_decoder_cocoa.m)
 * ============================================================================
 * Native macOS video decoding backend implementing VideoDecoderDriver on top
 * of AVURLAsset, AVAssetReader, and AVAssetReaderTrackOutput with
 * IOSurface-backed bi-planar NV12 output. Supports zero-copy GPU import into
 * graphvex GraphicsBackingImage (no CPU pixel copy) alongside MediaArena
 * CPU fallback for software or scrub-cache paths.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: AvfDecoder (avf/avf_decoder_cocoa.m)
 * ============================================================================
 * Bridges AVFoundation frame decoding into datamosh's VideoDecoderDriver seam.
 *
 * --CONSTANTS----------------------------
 * private  const d64 AVF_TRACK_LOAD_TIMEOUT_SEC   bounded async track wait (5s)
 * private  const u32 AVF_NON_IMAGE_SKIP_LIMIT     non-video sample skip cap
 *
 * --FIELDS-------------------------------
 * private  any assetHandle                        retained AVURLAsset
 * private  any trackHandle                        retained video AVAssetTrack
 * private  any readerHandle                       retained AVAssetReader
 * private  any outputHandle                       retained track output
 * private  u32 width / height                     coded pixel dimensions
 * private  u32 fpsNum / fpsDen                    nominal frame rate fraction
 * private  u64 durationUs                         duration in microseconds
 * private  u32 nextFrame                          next frame index counter
 * private  bool eof                               end-of-stream flag
 * private  utf8 codecName[]                       codec FourCC identifier
 *
 * --CONSTRUCTORS-------------------------
 * public   VideoDecoder_avf(...)                  opens video asset via AVFoundation
 *
 * --FUNCTIONS----------------------------
 * private  avfReadFrame(...)                      reads NV12 planes into MediaArena
 * private  avfReadBacking(...)                    wraps IOSurface zero-copy as GraphicsBackingImage
 * private  avfSeekUs(...)                         rebuilds AVAssetReader at targetUs
 * private  avfDestroy(...)                        releases handles and frees state
 * ============================================================================
 */

@interface VexAvfTrackLoader : NSObject
@property (nonatomic, retain) NSCondition *cond;
@property (nonatomic, retain) AVAssetTrack *track;
@property (nonatomic, assign) BOOL done;
@end

@implementation VexAvfTrackLoader
#if !__has_feature(objc_arc)
- (fn)dealloc
{
    [_cond release];
    [_track release];
    [super dealloc];
}
#endif
@end

;;GETTER
static any AvfState_asset(const AvfDecoderState *s)
{
    if (!s)
        return nullptr;

    return (*s).assetHandle;
}

;;SETTER
static fn AvfState_setAsset(AvfDecoderState *s, any h)
{
    if (!s)
        return;

    (*s).assetHandle = h;
}

;;GETTER
static any AvfState_track(const AvfDecoderState *s)
{
    if (!s)
        return nullptr;

    return (*s).trackHandle;
}

;;SETTER
static fn AvfState_setTrack(AvfDecoderState *s, any h)
{
    if (!s)
        return;

    (*s).trackHandle = h;
}

;;GETTER
static any AvfState_reader(const AvfDecoderState *s)
{
    if (!s)
        return nullptr;

    return (*s).readerHandle;
}

;;SETTER
static fn AvfState_setReader(AvfDecoderState *s, any h)
{
    if (!s)
        return;

    (*s).readerHandle = h;
}

;;GETTER
static any AvfState_output(const AvfDecoderState *s)
{
    if (!s)
        return nullptr;

    return (*s).outputHandle;
}

;;SETTER
static fn AvfState_setOutput(AvfDecoderState *s, any h)
{
    if (!s)
        return;

    (*s).outputHandle = h;
}

;;GETTER
static u32 AvfState_fpsNum(const AvfDecoderState *s)
{
    if (!s)
        return 30u;

    return (*s).fpsNum;
}

;;GETTER
static u32 AvfState_fpsDen(const AvfDecoderState *s)
{
    if (!s)
        return 1u;

    return (*s).fpsDen;
}

;;GETTER
static u32 AvfState_nextFrame(const AvfDecoderState *s)
{
    if (!s)
        return 0u;

    return (*s).nextFrame;
}

;;SETTER
static fn AvfState_setNextFrame(AvfDecoderState *s, u32 idx)
{
    if (!s)
        return;

    (*s).nextFrame = idx;
}

;;SETTER
static fn AvfState_setEof(AvfDecoderState *s, bool eof)
{
    if (!s)
        return;

    (*s).eof = eof;
}

;;GETTER
static string AvfState_codecName(const AvfDecoderState *s)
{
    if (!s)
        return "avf";

    return (*s).codecName;
}

;;GETTER
static utf8 *AvfState_codecBufMut(AvfDecoderState *s)
{
    if (!s)
        return nullptr;

    return (*s).codecName;
}

;;SETTER
static fn AvfState_setStreamMeta(AvfDecoderState *s, u32 w, u32 h,
                                 u32 fpsNum, u32 fpsDen, u64 durationUs,
                                 string codec)
{
    if (!s)
        return;

    (*s).width = w;
    (*s).height = h;
    (*s).fpsNum = fpsNum;
    (*s).fpsDen = fpsDen;
    (*s).durationUs = durationUs;
    utf8 *dst = AvfState_codecBufMut(s);
    if (codec && codec[0] != '\0') {
        snprintf(dst, AVF_CODEC_NAME_CAP, "%s", codec);
    } else {
        snprintf(dst, AVF_CODEC_NAME_CAP, "%s", "avf-video");
    }
}

static any avfRetainHandle(id obj)
{
    if (!obj)
        return nullptr;

#if __has_feature(objc_arc)
    return (__bridge_retained any) obj;
#else
    return (any) CFRetain((CFTypeRef) obj);
#endif
}

static fn avfReleaseHandle(any handle)
{
    if (!handle)
        return;

#if __has_feature(objc_arc)
    (discard) CFBridgingRelease(handle);
#else
    CFRelease((CFTypeRef) handle);
#endif
}

static fn avfFormatFourCC(u32 code, utf8 *dst, bytes cap)
{
    if (!dst || cap == 0u)
        return;

    u8 c0 = (u8) ((code >> 24) & 0xFFu);
    u8 c1 = (u8) ((code >> 16) & 0xFFu);
    u8 c2 = (u8) ((code >> 8) & 0xFFu);
    u8 c3 = (u8) (code & 0xFFu);
    bool printable = c0 >= 32u && c0 <= 126u &&
                     c1 >= 32u && c1 <= 126u &&
                     c2 >= 32u && c2 <= 126u &&
                     c3 >= 32u && c3 <= 126u;
    if (printable && cap >= 5u) {
        dst[0] = (utf8) c0;
        dst[1] = (utf8) c1;
        dst[2] = (utf8) c2;
        dst[3] = (utf8) c3;
        dst[4] = '\0';
    } else {
        snprintf(dst, cap, "%s", "avf-video");
    }
}

static bool avfRebuildReader(AvfDecoderState *s, u64 startUs)
{
    if (!s)
        return false;

    AVURLAsset *asset = (__bridge AVURLAsset*) AvfState_asset(s);
    AVAssetTrack *track = (__bridge AVAssetTrack*) AvfState_track(s);
    if (!asset || !track)
        return false;

    any prevOut = AvfState_output(s);
    any prevReader = AvfState_reader(s);
    if (prevReader) {
        AVAssetReader *oldReader = (__bridge AVAssetReader*) prevReader;
        if ([oldReader status] == AVAssetReaderStatusReading)
            [oldReader cancelReading];
    }
    AvfState_setOutput(s, nullptr);
    AvfState_setReader(s, nullptr);
    avfReleaseHandle(prevOut);
    avfReleaseHandle(prevReader);

    NSError *err = nil;
    AVAssetReader *reader = [[AVAssetReader alloc] initWithAsset:asset error:&err];
    if (!reader || err) {
#if !__has_feature(objc_arc)
        [reader release];
#endif
        return false;
    }

    if (startUs > 0u) {
        CMTime start = CMTimeMake((i64) startUs, 1000000);
        [reader setTimeRange:CMTimeRangeMake(start, kCMTimePositiveInfinity)];
    }

    NSDictionary *pixOpts = @{
        (id) kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (id) kCVPixelBufferIOSurfacePropertiesKey: @{}
    };
    AVAssetReaderTrackOutput *output =
        [[AVAssetReaderTrackOutput alloc] initWithTrack:track outputSettings:pixOpts];
    if (!output) {
#if !__has_feature(objc_arc)
        [reader release];
#endif
        return false;
    }
    [output setAlwaysCopiesSampleData:NO];

    if (![reader canAddOutput:output]) {
#if !__has_feature(objc_arc)
        [output release];
        [reader release];
#endif
        return false;
    }

    [reader addOutput:output];
    if (![reader startReading]) {
#if !__has_feature(objc_arc)
        [output release];
        [reader release];
#endif
        return false;
    }

    AvfState_setReader(s, avfRetainHandle(reader));
    AvfState_setOutput(s, avfRetainHandle(output));
    AvfState_setEof(s, false);
#if !__has_feature(objc_arc)
    [output release];
    [reader release];
#endif
    return true;
}

static bool avfReadFrame(any context, MediaArena arena, MediaFrame *outFrame)
{
    AvfDecoderState *s = (AvfDecoderState*) context;
    if (!s || !arena.pointer || arena.pointer == FREED || !outFrame)
        return false;

    @autoreleasepool {
        AVAssetReader *reader = (__bridge AVAssetReader*) AvfState_reader(s);
        AVAssetReaderTrackOutput *output = (__bridge AVAssetReaderTrackOutput*) AvfState_output(s);
        if (!reader || !output)
            return false;

        AVAssetReaderStatus status = [reader status];
        if (status == AVAssetReaderStatusFailed || status == AVAssetReaderStatusCancelled)
            return false;

        CMSampleBufferRef sample = nullptr;
        CVImageBufferRef imgBuf = nullptr;
        for (u32 attempt = 0u; attempt < AVF_NON_IMAGE_SKIP_LIMIT; attempt++) {
            sample = [output copyNextSampleBuffer];
            if (!sample) {
                AvfState_setEof(s, true);
                return false;
            }
            imgBuf = CMSampleBufferGetImageBuffer(sample);
            if (imgBuf)
                break;

            CFRelease(sample);
            sample = nullptr;
        }

        if (!sample || !imgBuf) {
            if (sample)
                CFRelease(sample);
            return false;
        }

        CVReturn lockRc = CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
        if (lockRc != kCVReturnSuccess) {
            CFRelease(sample);
            return false;
        }

        u32 w = (u32) CVPixelBufferGetWidth(imgBuf);
        u32 h = (u32) CVPixelBufferGetHeight(imgBuf);
        const u8 *srcY = (const u8*) CVPixelBufferGetBaseAddressOfPlane(imgBuf, 0u);
        const u8 *srcUV = (const u8*) CVPixelBufferGetBaseAddressOfPlane(imgBuf, 1u);
        bytes srcYStride = (bytes) CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 0u);
        bytes srcUVStride = (bytes) CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 1u);

        CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
        u64 ptsUs = 0u;
        if (CMTIME_IS_NUMERIC(pts)) {
            CMTime scaled = CMTimeConvertScale(pts, 1000000, kCMTimeRoundingMethod_RoundHalfAwayFromZero);
            if (scaled.value > 0)
                ptsUs = (u64) scaled.value;
        }

        u32 frameIdx = AvfState_nextFrame(s);
        MediaFrame frame = MediaArena_allocFrame(arena, w, h, MEDIA_PIXEL_NV12, ptsUs, frameIdx);
        u32 uvW = (w + 1u) / 2u;
        u32 uvH = (h + 1u) / 2u;
        bytes uvRowBytes = (bytes) uvW * 2u;
        if (!srcY || !srcUV || srcYStride < (bytes) w || srcUVStride < uvRowBytes ||
            !MediaFrame_isValid(&frame)) {
            CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
            CFRelease(sample);
            return false;
        }

        u8 *dstY = frame.data;
        for (u32 y = 0u; y < h; y++) {
            memcpy(dstY + (bytes) y * (bytes) w,
                   srcY + (bytes) y * srcYStride,
                   (bytes) w);
        }
        u8 *dstUV = dstY + (bytes) w * (bytes) h;
        for (u32 y = 0u; y < uvH; y++) {
            memcpy(dstUV + (bytes) y * uvRowBytes,
                   srcUV + (bytes) y * srcUVStride,
                   uvRowBytes);
        }

        CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
        CFRelease(sample);
        AvfState_setNextFrame(s, frameIdx + 1u);
        *outFrame = frame;
        return true;
    }
}

static bool avfReadBacking(any context, Graphics g, GraphicsBackingImage *outBacking,
                           u64 *outPtsUs, u32 *outFrameIndex)
{
    AvfDecoderState *s = (AvfDecoderState*) context;
    if (!s || !g.pointer || g.pointer == FREED || !outBacking)
        return false;

    @autoreleasepool {
        AVAssetReader *reader = (__bridge AVAssetReader*) AvfState_reader(s);
        AVAssetReaderTrackOutput *output = (__bridge AVAssetReaderTrackOutput*) AvfState_output(s);
        if (!reader || !output)
            return false;

        AVAssetReaderStatus status = [reader status];
        if (status == AVAssetReaderStatusFailed || status == AVAssetReaderStatusCancelled)
            return false;

        CMSampleBufferRef sample = nullptr;
        CVImageBufferRef imgBuf = nullptr;
        for (u32 attempt = 0u; attempt < AVF_NON_IMAGE_SKIP_LIMIT; attempt++) {
            sample = [output copyNextSampleBuffer];
            if (!sample) {
                AvfState_setEof(s, true);
                return false;
            }
            imgBuf = CMSampleBufferGetImageBuffer(sample);
            if (imgBuf)
                break;

            CFRelease(sample);
            sample = nullptr;
        }

        if (!sample || !imgBuf) {
            if (sample)
                CFRelease(sample);
            return false;
        }

        IOSurfaceRef surf = CVPixelBufferGetIOSurface(imgBuf);
        if (!surf) {
            CFRelease(sample);
            return false;
        }

        u32 w = (u32) CVPixelBufferGetWidth(imgBuf);
        u32 h = (u32) CVPixelBufferGetHeight(imgBuf);
        CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
        u64 ptsUs = 0u;
        if (CMTIME_IS_NUMERIC(pts)) {
            CMTime scaled = CMTimeConvertScale(pts, 1000000, kCMTimeRoundingMethod_RoundHalfAwayFromZero);
            if (scaled.value > 0)
                ptsUs = (u64) scaled.value;
        }

        GraphicsBackingImage backing = GraphicsBackingImage(g, (any) surf, w, h, PIXEL_FORMAT_NV12);
        CFRelease(sample);
        if (!GraphicsBackingImage_isValid(&backing))
            return false;

        u32 frameIdx = AvfState_nextFrame(s);
        AvfState_setNextFrame(s, frameIdx + 1u);
        *outBacking = backing;
        if (outPtsUs)
            *outPtsUs = ptsUs;

        if (outFrameIndex)
            *outFrameIndex = frameIdx;

        return true;
    }
}

static bool avfSeekUs(any context, u64 targetUs)
{
    AvfDecoderState *s = (AvfDecoderState*) context;
    if (!s)
        return false;

    @autoreleasepool {
        if (!avfRebuildReader(s, targetUs))
            return false;

        u32 fpsNum = AvfState_fpsNum(s);
        u32 fpsDen = AvfState_fpsDen(s);
        u64 estIdx = 0u;
        if (fpsNum > 0u && fpsDen > 0u)
            estIdx = (targetUs * (u64) fpsNum) / (1000000ULL * (u64) fpsDen);

        AvfState_setNextFrame(s, (u32) estIdx);
        return true;
    }
}

static fn avfDestroy(any context)
{
    AvfDecoderState *s = (AvfDecoderState*) context;
    if (!s)
        return;

    @autoreleasepool {
        any readerHandle = AvfState_reader(s);
        if (readerHandle) {
            AVAssetReader *reader = (__bridge AVAssetReader*) readerHandle;
            if ([reader status] == AVAssetReaderStatusReading)
                [reader cancelReading];
        }

        avfReleaseHandle(AvfState_output(s));
        avfReleaseHandle(readerHandle);
        avfReleaseHandle(AvfState_track(s));
        avfReleaseHandle(AvfState_asset(s));
        AvfState_setOutput(s, nullptr);
        AvfState_setReader(s, nullptr);
        AvfState_setTrack(s, nullptr);
        AvfState_setAsset(s, nullptr);
    }

    MemoryArena_free(Datamosh_arena(), s);
}

static AVAssetTrack *avfLoadFirstVideoTrack(AVURLAsset *asset)
{
    if (!asset)
        return nil;

    VexAvfTrackLoader *loader = [[VexAvfTrackLoader alloc] init];
    NSCondition *cond = [[NSCondition alloc] init];
    if (!loader || !cond) {
#if !__has_feature(objc_arc)
        [loader release];
        [cond release];
#endif
        return nil;
    }

    [loader setCond:cond];
    [loader setDone:NO];
    [loader setTrack:nil];
#if !__has_feature(objc_arc)
    [cond release];
    [loader retain];
#endif

    [asset loadTracksWithMediaType:AVMediaTypeVideo
                 completionHandler:^(NSArray<AVAssetTrack *> *tracks, NSError *loadErr) {
        (discard) loadErr;
        NSCondition *c = [loader cond];
        [c lock];
        if (tracks && [tracks count] > 0u)
            [loader setTrack:[tracks objectAtIndex:0u]];
        [loader setDone:YES];
        [c signal];
        [c unlock];
#if !__has_feature(objc_arc)
        [loader release];
#endif
    }];

    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:AVF_TRACK_LOAD_TIMEOUT_SEC];
    [cond lock];
    while (![loader done]) {
        if (![cond waitUntilDate:deadline])
            break;
    }
    AVAssetTrack *result = [loader track];
#if !__has_feature(objc_arc)
    if (result)
        [[result retain] autorelease];
#endif
    [cond unlock];
#if !__has_feature(objc_arc)
    [loader release];
#endif
    return result;
}

;;CONSTRUCTOR
/**
 * Opens a media file on disk using AVFoundation AVURLAsset / AVAssetReader
 * configured for IOSurface-backed bi-planar NV12 output. Supports zero-copy
 * GraphicsBackingImage output as well as MediaArena CPU decoding.
 * Returns nullptr cleanly if the path is missing, unreadable, or carries no
 * video track.
 * @param path NUL-terminated filesystem path to a video file
 * @return owned VideoDecoder instance, or nullptr on failure
 */
VideoDecoder VideoDecoder_avf(string path)
{
    VideoDecoder empty;
    empty.id = 0u;
    empty.pointer = nullptr;

    if (!path || path[0] == '\0')
        return empty;

    @autoreleasepool {
        NSString *nsPath = [NSString stringWithUTF8String:path];
        if (!nsPath)
            return empty;

        NSFileManager *fm = [NSFileManager defaultManager];
        BOOL isDir = NO;
        if (![fm fileExistsAtPath:nsPath isDirectory:&isDir] || isDir)
            return empty;

        NSURL *url = [NSURL fileURLWithPath:nsPath];
        if (!url)
            return empty;

        NSDictionary *opts = @{
            AVURLAssetPreferPreciseDurationAndTimingKey: @YES
        };
        AVURLAsset *asset = [[AVURLAsset alloc] initWithURL:url options:opts];
        if (!asset)
            return empty;

        AVAssetTrack *track = avfLoadFirstVideoTrack(asset);
        if (!track) {
#if !__has_feature(objc_arc)
            [asset release];
#endif
            return empty;
        }

        CGSize natSize = [track naturalSize];
        if (natSize.width < 1.0 || natSize.height < 1.0) {
#if !__has_feature(objc_arc)
            [asset release];
#endif
            return empty;
        }

        u32 width = (u32) (natSize.width + 0.5);
        u32 height = (u32) (natSize.height + 0.5);
        f32 nomFps = [track nominalFrameRate];
        u32 fpsNum = 30u;
        u32 fpsDen = 1u;
        if (nomFps > 0.01f) {
            f32 rounded = floorf(nomFps + 0.5f);
            if (fabsf(nomFps - rounded) < 0.01f) {
                fpsNum = (u32) rounded;
                fpsDen = 1u;
            } else {
                fpsNum = (u32) (nomFps * 1000.0f + 0.5f);
                fpsDen = 1000u;
            }
        }

        CMTime dur = [track timeRange].duration;
        if (!CMTIME_IS_NUMERIC(dur) || CMTimeGetSeconds(dur) <= 0.0)
            dur = [asset duration];

        u64 durationUs = 0u;
        if (CMTIME_IS_NUMERIC(dur)) {
            CMTime scaled = CMTimeConvertScale(dur, 1000000, kCMTimeRoundingMethod_RoundHalfAwayFromZero);
            if (scaled.value > 0)
                durationUs = (u64) scaled.value;
        }

        utf8 codecBuf[AVF_CODEC_NAME_CAP];
        snprintf(codecBuf, sizeof(codecBuf), "%s", "avf-video");
        NSArray *descs = [track formatDescriptions];
        if (descs && [descs count] > 0u) {
            CMFormatDescriptionRef desc = (__bridge CMFormatDescriptionRef) [descs objectAtIndex:0u];
            if (desc) {
                u32 fourcc = (u32) CMFormatDescriptionGetMediaSubType(desc);
                avfFormatFourCC(fourcc, codecBuf, sizeof(codecBuf));
            }
        }

        AvfDecoderState *state = (AvfDecoderState*) MemoryArena_alloc(
            Datamosh_arena(), 0, sizeof(AvfDecoderState));
        if (!state) {
#if !__has_feature(objc_arc)
            [asset release];
#endif
            return empty;
        }

        memset(state, 0, sizeof(AvfDecoderState));
        AvfState_setAsset(state, avfRetainHandle(asset));
        AvfState_setTrack(state, avfRetainHandle(track));
        AvfState_setStreamMeta(state, width, height, fpsNum, fpsDen, durationUs, (string) codecBuf);
#if !__has_feature(objc_arc)
        [asset release];
#endif

        if (!avfRebuildReader(state, 0u)) {
            avfDestroy(state);
            return empty;
        }

        VideoDecoderDriver drv;
        memset(&drv, 0, sizeof(drv));
        drv.name = "avfoundation";
        drv.context = state;
        drv.readFrame = avfReadFrame;
        drv.readBacking = avfReadBacking;
        drv.seekUs = avfSeekUs;
        drv.destroyContext = avfDestroy;

        VideoStreamInfo info;
        memset(&info, 0, sizeof(info));
        info.codecName = AvfState_codecName(state);
        info.durationUs = durationUs;
        info.width = width;
        info.height = height;
        info.fpsNum = fpsNum;
        info.fpsDen = fpsDen;
        info.format = MEDIA_PIXEL_NV12;

        VideoDecoder dec = VideoDecoder(&drv, &info);
        if (!dec.pointer || dec.pointer == FREED) {
            avfDestroy(state);
            return empty;
        }

        return dec;
    }
}
