/**
 * avf/avf_convert_cocoa.m -- macOS AVFoundation video/audio converter backend
 * supporting zero-reencode passthrough remux and hardware-accelerated transcode
 * with preferredTransform preservation and atomic temporary output replacement.
 */

#define Rect MacOSQuickDrawRect
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#undef Rect

#include "vex.h"
#include "avf/avf_convert.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

;;PLATFORM_EXCLUSIVE("macOS")
;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: AvfConvert (graphvex/datamosh/avf/avf_convert_cocoa.m)
 * ============================================================================
 * Native macOS AVFoundation conversion backend. Executes passthrough container
 * remuxes via AVAssetExportSession (AVAssetExportPresetPassthrough) and
 * hardware-accelerated video/audio transcodes via AVAssetReader + AVAssetWriter
 * with cooperative cancellation, progress reporting, preferredTransform
 * preservation, and atomic .tmp to dst rename.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: AvfConvert (avf/avf_convert_cocoa.m)
 * ============================================================================
 * Native AVFoundation passthrough remux and streaming hardware transcode.
 *
 * --FUNCTIONS----------------------------
 * public   AvfConvert_video   remuxes or hardware-transcodes video files
 * public   AvfConvert_audio   converts audio files natively via AVFoundation
 *
 * --GETTERS------------------------------
 * private  avfOptsVideoCodec       reads videoCodec from ConvertOptions
 * private  avfOptsMaxWidth         reads maxWidth from ConvertOptions
 * private  avfOptsMaxHeight        reads maxHeight from ConvertOptions
 * private  avfOptsVideoBitrate     reads videoBitrateBps from ConvertOptions
 * private  avfOptsPreserveXform    reads preserveTransform from ConvertOptions
 * ============================================================================
 */

;;GETTER
static ConvertVideoCodec avfOptsVideoCodec(const ConvertOptions *opts)
{
    return opts ? (*opts).videoCodec : CONVERT_VCODEC_AUTO;
}

;;GETTER
static u32 avfOptsMaxWidth(const ConvertOptions *opts)
{
    return opts ? (*opts).maxWidth : 0u;
}

;;GETTER
static u32 avfOptsMaxHeight(const ConvertOptions *opts)
{
    return opts ? (*opts).maxHeight : 0u;
}

;;GETTER
static u32 avfOptsVideoBitrate(const ConvertOptions *opts)
{
    return opts ? (*opts).videoBitrateBps : 0u;
}

;;GETTER
static bool avfOptsPreserveXform(const ConvertOptions *opts)
{
    return opts ? (*opts).preserveTransform : true;
}

static fn avfSetError(utf8 *errBuf, bytes errCap, string msg)
{
    if (errBuf && errCap > 0u)
        snprintf(errBuf, errCap, "%s", msg ? msg : "AVFoundation conversion failed");
}

static bool avfExtEq(string a, string b)
{
    if (!a || !b)
        return false;

    while (*a != '\0' && *b != '\0') {
        if (tolower((u8) *a) != tolower((u8) *b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static AVFileType avfFileTypeForPath(string dstPath)
{
    if (!dstPath || dstPath[0] == '\0')
        return nil;

    string dot = nullptr;
    string p = dstPath;
    while (*p != '\0') {
        if (*p == '/' || *p == '\\')
            dot = nullptr;
        else if (*p == '.')
            dot = p + 1;
        p++;
    }
    if (!dot || dot[0] == '\0')
        return nil;

    if (avfExtEq(dot, "mov"))
        return AVFileTypeQuickTimeMovie;
    if (avfExtEq(dot, "mp4"))
        return AVFileTypeMPEG4;
    if (avfExtEq(dot, "m4v"))
        return AVFileTypeAppleM4V;
    if (avfExtEq(dot, "3gp"))
        return AVFileType3GPP;
    if (avfExtEq(dot, "m4a"))
        return AVFileTypeAppleM4A;
    if (avfExtEq(dot, "wav"))
        return AVFileTypeWAVE;
    if (avfExtEq(dot, "aiff") || avfExtEq(dot, "aif"))
        return AVFileTypeAIFF;
    if (avfExtEq(dot, "caf"))
        return AVFileTypeCoreAudioFormat;

    return nil;
}

static AVVideoCodecType avfVideoCodecForOption(ConvertVideoCodec codec)
{
    switch (codec) {
        case CONVERT_VCODEC_HEVC:        return AVVideoCodecTypeHEVC;
        case CONVERT_VCODEC_PRORES_422:  return AVVideoCodecTypeAppleProRes422;
        case CONVERT_VCODEC_PRORES_4444: return AVVideoCodecTypeAppleProRes4444;
        case CONVERT_VCODEC_H264:
        case CONVERT_VCODEC_AUTO:
        default:                         return AVVideoCodecTypeH264;
    }
}

static bool avfRunExportSession(AVURLAsset *asset, NSString *preset,
                                AVFileType outType, string dstPath,
                                ConvertProgressFn onProgress, any progressUd,
                                volatile bool *cancelFlag,
                                utf8 *errBuf, bytes errCap)
{
    AVAssetExportSession *session = [[AVAssetExportSession alloc] initWithAsset:asset presetName:preset];
    if (!session) {
        avfSetError(errBuf, errCap, "failed to create AVAssetExportSession");
        return false;
    }

    utf8 tmpPath[1024];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", dstPath);
    remove(tmpPath);

    NSString *nsTmp = [NSString stringWithUTF8String:tmpPath];
    NSURL *tmpUrl = nsTmp ? [NSURL fileURLWithPath:nsTmp] : nil;
    if (!tmpUrl) {
#if !__has_feature(objc_arc)
        [session release];
#endif
        avfSetError(errBuf, errCap, "invalid destination path");
        return false;
    }

    [session setOutputURL:tmpUrl];
    [session setOutputFileType:outType];
    [session setShouldOptimizeForNetworkUse:YES];

    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [session exportAsynchronouslyWithCompletionHandler:^{
        dispatch_semaphore_signal(sem);
    }];

    while (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC)) != 0) {
        if (cancelFlag && *cancelFlag) {
            [session cancelExport];
            break;
        }
        if (onProgress)
            onProgress([session progress], progressUd);
    }

    if (cancelFlag && *cancelFlag)
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));

    AVAssetExportSessionStatus st = [session status];
    bool ok = (st == AVAssetExportSessionStatusCompleted);
    if (!ok) {
        NSError *err = [session error];
        if (err && [err localizedDescription])
            avfSetError(errBuf, errCap, [[err localizedDescription] UTF8String]);
        else if (st == AVAssetExportSessionStatusCancelled)
            avfSetError(errBuf, errCap, "export cancelled");
        else
            avfSetError(errBuf, errCap, "AVAssetExportSession failed");
    }

#if !__has_feature(objc_arc)
    dispatch_release(sem);
    [session release];
#endif

    if (ok) {
        if (rename(tmpPath, dstPath) != 0) {
            remove(tmpPath);
            avfSetError(errBuf, errCap, "failed to rename temporary export file");
            return false;
        }
        if (onProgress)
            onProgress(1.0f, progressUd);
    } else {
        remove(tmpPath);
    }
    return ok;
}

static bool avfRunHardwareTranscode(AVURLAsset *asset, AVFileType outType,
                                    string dstPath, const ConvertOptions *opts,
                                    ConvertProgressFn onProgress, any progressUd,
                                    volatile bool *cancelFlag,
                                    utf8 *errBuf, bytes errCap)
{
    ConvertOptions cfg = opts ? *opts : ConvertOptions_default();
    u32 maxW = avfOptsMaxWidth(&cfg);
    u32 maxH = avfOptsMaxHeight(&cfg);
    u32 bitrate = avfOptsVideoBitrate(&cfg);
    ConvertVideoCodec vcodec = avfOptsVideoCodec(&cfg);
    bool keepXform = avfOptsPreserveXform(&cfg);

    dispatch_semaphore_t trackSem = dispatch_semaphore_create(0);
    __block AVAssetTrack *videoTrack = nil;
    [asset loadTracksWithMediaType:AVMediaTypeVideo
                 completionHandler:^(NSArray<AVAssetTrack *> *tracks, NSError *loadErr) {
        (discard) loadErr;
        if (tracks && [tracks count] > 0u) {
            videoTrack = [tracks objectAtIndex:0u];
#if !__has_feature(objc_arc)
            [videoTrack retain];
#endif
        }
        dispatch_semaphore_signal(trackSem);
    }];
    dispatch_semaphore_wait(trackSem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
#if !__has_feature(objc_arc)
    dispatch_release(trackSem);
#endif

    if (!videoTrack) {
        avfSetError(errBuf, errCap, "source asset has no video track");
        return false;
    }

    CGSize natSize = [videoTrack naturalSize];
    u32 outW = (u32) (natSize.width + 0.5);
    u32 outH = (u32) (natSize.height + 0.5);
    if (outW == 0u || outH == 0u) {
#if !__has_feature(objc_arc)
        [videoTrack release];
#endif
        avfSetError(errBuf, errCap, "invalid source video dimensions");
        return false;
    }

    if (maxW > 0u && outW > maxW) {
        outH = (u32) (((u64) outH * (u64) maxW) / (u64) outW);
        outW = maxW;
    }
    if (maxH > 0u && outH > maxH) {
        outW = (u32) (((u64) outW * (u64) maxH) / (u64) outH);
        outH = maxH;
    }
    outW = (outW & ~1u) > 0u ? (outW & ~1u) : 2u;
    outH = (outH & ~1u) > 0u ? (outH & ~1u) : 2u;

    utf8 tmpPath[1024];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", dstPath);
    remove(tmpPath);

    NSError *err = nil;
    AVAssetReader *reader = [[AVAssetReader alloc] initWithAsset:asset error:&err];
    if (!reader || err) {
#if !__has_feature(objc_arc)
        [reader release];
        [videoTrack release];
#endif
        avfSetError(errBuf, errCap, "failed to initialize AVAssetReader");
        return false;
    }

    NSDictionary *readOpts = @{
        (id) kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
    };
    AVAssetReaderTrackOutput *readerOut =
        [[AVAssetReaderTrackOutput alloc] initWithTrack:videoTrack outputSettings:readOpts];
    [readerOut setAlwaysCopiesSampleData:NO];

    NSString *nsTmp = [NSString stringWithUTF8String:tmpPath];
    NSURL *tmpUrl = nsTmp ? [NSURL fileURLWithPath:nsTmp] : nil;
    AVAssetWriter *writer = tmpUrl
        ? [[AVAssetWriter alloc] initWithURL:tmpUrl fileType:outType error:&err]
        : nil;

    if (!readerOut || !writer || err || ![reader canAddOutput:readerOut]) {
#if !__has_feature(objc_arc)
        [writer release];
        [readerOut release];
        [reader release];
        [videoTrack release];
#endif
        avfSetError(errBuf, errCap, "failed to initialize AVAssetWriter");
        return false;
    }
    [reader addOutput:readerOut];

    NSMutableDictionary *videoSettings = [NSMutableDictionary dictionaryWithDictionary:@{
        AVVideoCodecKey: avfVideoCodecForOption(vcodec),
        AVVideoWidthKey: @(outW),
        AVVideoHeightKey: @(outH),
    }];
    if (bitrate > 0u) {
        [videoSettings setObject:@{ AVVideoAverageBitRateKey: @(bitrate) }
                          forKey:AVVideoCompressionPropertiesKey];
    }

    AVAssetWriterInput *writerIn =
        [[AVAssetWriterInput alloc] initWithMediaType:AVMediaTypeVideo outputSettings:videoSettings];
    [writerIn setExpectsMediaDataInRealTime:NO];
    if (keepXform)
        [writerIn setTransform:[videoTrack preferredTransform]];

    if (!writerIn || ![writer canAddInput:writerIn]) {
#if !__has_feature(objc_arc)
        [writerIn release];
        [writer release];
        [readerOut release];
        [reader release];
        [videoTrack release];
#endif
        avfSetError(errBuf, errCap, "AVAssetWriter rejected video codec settings");
        return false;
    }
    [writer addInput:writerIn];

    CMTime dur = [videoTrack timeRange].duration;
    d64 durSec = CMTIME_IS_NUMERIC(dur) ? CMTimeGetSeconds(dur) : 0.0;

    bool ok = false;
    if ([reader startReading] && [writer startWriting]) {
        [writer startSessionAtSourceTime:kCMTimeZero];
        bool cancelled = false;
        while ([reader status] == AVAssetReaderStatusReading) {
            if (cancelFlag && *cancelFlag) {
                cancelled = true;
                [reader cancelReading];
                [writer cancelWriting];
                break;
            }
            if (![writerIn isReadyForMoreMediaData]) {
                usleep(2000u);
                continue;
            }
            CMSampleBufferRef sample = [readerOut copyNextSampleBuffer];
            if (!sample)
                break;

            if (onProgress && durSec > 0.0) {
                CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
                if (CMTIME_IS_NUMERIC(pts)) {
                    f32 p = (f32) (CMTimeGetSeconds(pts) / durSec);
                    onProgress(p, progressUd);
                }
            }
            [writerIn appendSampleBuffer:sample];
            CFRelease(sample);
        }

        if (!cancelled) {
            [writerIn markAsFinished];
            dispatch_semaphore_t finSem = dispatch_semaphore_create(0);
            [writer finishWritingWithCompletionHandler:^{
                dispatch_semaphore_signal(finSem);
            }];
            dispatch_semaphore_wait(finSem, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC));
#if !__has_feature(objc_arc)
            dispatch_release(finSem);
#endif
            ok = ([writer status] == AVAssetWriterStatusCompleted);
            if (!ok && [writer error] && [[writer error] localizedDescription])
                avfSetError(errBuf, errCap, [[[writer error] localizedDescription] UTF8String]);
        }
    } else {
        avfSetError(errBuf, errCap, "failed to start AVAssetReader/AVAssetWriter session");
    }

#if !__has_feature(objc_arc)
    [writerIn release];
    [writer release];
    [readerOut release];
    [reader release];
    [videoTrack release];
#endif

    if (ok) {
        if (rename(tmpPath, dstPath) != 0) {
            remove(tmpPath);
            avfSetError(errBuf, errCap, "failed to rename transcoded file");
            return false;
        }
        if (onProgress)
            onProgress(1.0f, progressUd);
    } else {
        remove(tmpPath);
    }
    return ok;
}

bool AvfConvert_video(string srcPath, string dstPath,
                      const ConvertOptions *opts, bool passthrough,
                      ConvertProgressFn onProgress, any progressUd,
                      volatile bool *cancelFlag,
                      utf8 *errBuf, bytes errCap)
{
    if (!srcPath || srcPath[0] == '\0' || !dstPath || dstPath[0] == '\0') {
        avfSetError(errBuf, errCap, "empty source or destination path");
        return false;
    }

    @autoreleasepool {
        AVFileType outType = avfFileTypeForPath(dstPath);
        if (!outType) {
            avfSetError(errBuf, errCap, "unsupported output video container on macOS");
            return false;
        }

        NSString *nsSrc = [NSString stringWithUTF8String:srcPath];
        if (!nsSrc || ![[NSFileManager defaultManager] fileExistsAtPath:nsSrc]) {
            avfSetError(errBuf, errCap, "source video file does not exist");
            return false;
        }

        NSURL *srcUrl = [NSURL fileURLWithPath:nsSrc];
        AVURLAsset *asset = [[AVURLAsset alloc] initWithURL:srcUrl options:nil];
        if (!asset) {
            avfSetError(errBuf, errCap, "failed to open source AVURLAsset");
            return false;
        }

        bool ok = false;
        if (passthrough) {
            ok = avfRunExportSession(asset, AVAssetExportPresetPassthrough, outType,
                                     dstPath, onProgress, progressUd, cancelFlag, errBuf, errCap);
            if (!ok && !(cancelFlag && *cancelFlag)) {
                ok = avfRunHardwareTranscode(asset, outType, dstPath, opts,
                                             onProgress, progressUd, cancelFlag, errBuf, errCap);
            }
        } else {
            ok = avfRunHardwareTranscode(asset, outType, dstPath, opts,
                                         onProgress, progressUd, cancelFlag, errBuf, errCap);
        }

#if !__has_feature(objc_arc)
        [asset release];
#endif
        return ok;
    }
}

bool AvfConvert_audio(string srcPath, string dstPath,
                      const ConvertOptions *opts,
                      ConvertProgressFn onProgress, any progressUd,
                      volatile bool *cancelFlag,
                      utf8 *errBuf, bytes errCap)
{
    (discard) opts;
    if (!srcPath || srcPath[0] == '\0' || !dstPath || dstPath[0] == '\0') {
        avfSetError(errBuf, errCap, "empty source or destination audio path");
        return false;
    }

    @autoreleasepool {
        AVFileType outType = avfFileTypeForPath(dstPath);
        if (!outType) {
            avfSetError(errBuf, errCap, "unsupported output audio container on macOS");
            return false;
        }

        NSString *nsSrc = [NSString stringWithUTF8String:srcPath];
        if (!nsSrc || ![[NSFileManager defaultManager] fileExistsAtPath:nsSrc]) {
            avfSetError(errBuf, errCap, "source audio file does not exist");
            return false;
        }

        NSURL *srcUrl = [NSURL fileURLWithPath:nsSrc];
        AVURLAsset *asset = [[AVURLAsset alloc] initWithURL:srcUrl options:nil];
        if (!asset) {
            avfSetError(errBuf, errCap, "failed to open source audio AVURLAsset");
            return false;
        }

        bool ok = avfRunExportSession(asset, AVAssetExportPresetAppleM4A, outType,
                                      dstPath, onProgress, progressUd, cancelFlag, errBuf, errCap);
#if !__has_feature(objc_arc)
        [asset release];
#endif
        return ok;
    }
}
