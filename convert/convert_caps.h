#ifndef GRAPHVEX_DATAMOSH_CONVERT_CAPS_H
#define GRAPHVEX_DATAMOSH_CONVERT_CAPS_H

/**
 * convert/convert_caps.h -- OS-native media conversion capability probe,
 * ConvertPlan routing (passthrough vs hardware transcode vs external hook),
 * and API-only ConvertExternalDriver seam (zero third-party code vendored).
 */

#include "vex.h"

#define CONVERT_EXT_CAP    16u
#define CONVERT_REASON_CAP 192u

;;CLASSNAME("ConvertMediaKind")

typedef enum ConvertMediaKind {
    CONVERT_MEDIA_UNKNOWN = 0u,
    CONVERT_MEDIA_VIDEO   = 1u,
    CONVERT_MEDIA_AUDIO   = 2u,
    CONVERT_MEDIA_IMAGE   = 3u,
} ConvertMediaKind;

;;CLASSNAME("ConvertMode")

typedef enum ConvertMode {
    CONVERT_MODE_UNSUPPORTED   = 0u,
    CONVERT_MODE_PASSTHROUGH   = 1u,
    CONVERT_MODE_TRANSCODE     = 2u,
    CONVERT_MODE_EXTERNAL_HOOK = 3u,
} ConvertMode;

;;CLASSNAME("ConvertVideoCodec")

typedef enum ConvertVideoCodec {
    CONVERT_VCODEC_AUTO        = 0u,
    CONVERT_VCODEC_PASSTHROUGH = 1u,
    CONVERT_VCODEC_H264        = 2u,
    CONVERT_VCODEC_HEVC        = 3u,
    CONVERT_VCODEC_PRORES_422  = 4u,
    CONVERT_VCODEC_PRORES_4444 = 5u,
} ConvertVideoCodec;

;;CLASSNAME("ConvertAudioCodec")

typedef enum ConvertAudioCodec {
    CONVERT_ACODEC_AUTO        = 0u,
    CONVERT_ACODEC_PASSTHROUGH = 1u,
    CONVERT_ACODEC_AAC         = 2u,
    CONVERT_ACODEC_ALAC        = 3u,
    CONVERT_ACODEC_PCM_WAV     = 4u,
    CONVERT_ACODEC_FLAC        = 5u,
} ConvertAudioCodec;

;;CLASSNAME("ConvertOptions")

/**
 * Caller-supplied conversion parameters for ConvertCaps_probe and ConvertJob_start.
 * videoCodec         requested output video codec (AUTO selects H.264/HEVC)
 * audioCodec         requested output audio codec (AUTO selects AAC/PCM)
 * maxWidth           optional output width cap in pixels (0 keeps source)
 * maxHeight          optional output height cap in pixels (0 keeps source)
 * videoBitrateBps    target video bitrate in bits/sec (0 uses codec default)
 * audioBitrateBps    target audio bitrate in bits/sec (0 uses 192 kbps)
 * preserveTransform  true to preserve source rotation/preferredTransform
 * preserveMetadata   true to preserve container metadata/color tags
 * stripAudio         true to omit audio tracks during video conversion
 */
typedef struct ConvertOptions {
    ConvertVideoCodec videoCodec;
    ConvertAudioCodec audioCodec;
    u32 maxWidth;
    u32 maxHeight;
    u32 videoBitrateBps;
    u32 audioBitrateBps;
    bool preserveTransform;
    bool preserveMetadata;
    bool stripAudio;
} ConvertOptions;

;;CLASSNAME("ConvertPlan")

/**
 * Resolved execution plan produced by ConvertCaps_probe.
 * mediaKind     detected category (video, audio, image, unknown)
 * mode          resolved execution route (passthrough, transcode, hook, unsupported)
 * srcContainer  normalized lowercase source extension
 * dstContainer  normalized lowercase destination extension
 * reason        human-readable explanation of the chosen route or blocker
 */
typedef struct ConvertPlan {
    ConvertMediaKind mediaKind;
    ConvertMode mode;
    utf8 srcContainer[CONVERT_EXT_CAP];
    utf8 dstContainer[CONVERT_EXT_CAP];
    utf8 reason[CONVERT_REASON_CAP];
} ConvertPlan;

typedef fn (*ConvertProgressFn)(f32 progress, any userdata);

typedef bool (*ConvertExternalCanHandleFn)(any context, string srcPath, string dstPath,
                                           const ConvertOptions *opts);
typedef bool (*ConvertExternalRunFn)(any context, string srcPath, string dstPath,
                                     const ConvertOptions *opts,
                                     ConvertProgressFn onProgress, any progressUd,
                                     volatile bool *cancelFlag,
                                     utf8 *errBuf, bytes errCap);

;;CLASSNAME("ConvertExternalDriver")

/**
 * API-only optional external converter seam (e.g. caller-wired ffmpeg CLI or
 * libav* bridge). Zero third-party or FFmpeg source code is vendored in datamosh.
 * name       human-readable driver identifier (e.g. "ffmpeg-cli")
 * context    opaque caller-owned state passed to callbacks
 * canHandle  returns true if this external driver handles srcPath to dstPath
 * run        executes conversion with progress callback and cooperative cancel
 */
typedef struct ConvertExternalDriver {
    string name;
    any context;
    ConvertExternalCanHandleFn canHandle;
    ConvertExternalRunFn run;
} ConvertExternalDriver;

ConvertOptions ConvertOptions_default();

bool ConvertCaps_canReadVideoExt(string ext);
bool ConvertCaps_canWriteVideoExt(string ext);
bool ConvertCaps_canReadAudioExt(string ext);
bool ConvertCaps_canWriteAudioExt(string ext);

bool ConvertCaps_probe(string srcPath, string dstPath,
                       const ConvertOptions *opts,
                       const ConvertExternalDriver *extHook,
                       ConvertPlan *outPlan);

#endif
