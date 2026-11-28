#include "vex.h"
#include "convert/convert_caps.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ConvertCaps (graphvex/datamosh/convert/convert_caps.c)
 * ============================================================================
 * Runtime capability table and conversion route planner for datamosh/convert.
 * Classifies source and destination extensions into video or audio media kinds,
 * determines whether a conversion can run as a zero-reencode passthrough remux,
 * hardware-accelerated native transcode, or optional caller-supplied
 * ConvertExternalDriver hook, and explains any unsupported combination cleanly.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ConvertCaps (convert/convert_caps.c)
 * ============================================================================
 * Extension classifiers and ConvertCaps_probe route planner.
 *
 * --FUNCTIONS----------------------------
 * public   ConvertOptions_default       returns sensible default conversion opts
 * public   ConvertCaps_canReadVideoExt  checks native OS video decode support
 * public   ConvertCaps_canWriteVideoExt checks native OS video encode support
 * public   ConvertCaps_canReadAudioExt  checks native OS audio decode support
 * public   ConvertCaps_canWriteAudioExt checks native OS audio encode support
 * public   ConvertCaps_probe            computes ConvertPlan for src to dst
 *
 * --GETTERS------------------------------
 * private  convertOptsVideoCodec        reads videoCodec from ConvertOptions
 * private  convertOptsMaxWidth          reads maxWidth from ConvertOptions
 * private  convertOptsMaxHeight         reads maxHeight from ConvertOptions
 * private  convertOptsVideoBitrate      reads videoBitrateBps
 * private  convertOptsStripAudio        reads stripAudio flag
 * private  convertHookCanHandle         reads canHandle callback
 * private  convertHookRun               reads run callback
 * private  convertHookContext           reads context pointer
 * private  convertHookName              reads driver display name
 * private  convertPlanSrcBuf            borrows mutable srcContainer buffer
 * private  convertPlanDstBuf            borrows mutable dstContainer buffer
 * private  convertPlanReasonBuf         borrows mutable reason buffer
 *
 * --SETTERS------------------------------
 * private  convertOptsInitDefaults      sets default ConvertOptions fields
 * private  convertPlanSetRoute          sets mediaKind and mode on ConvertPlan
 * ============================================================================
 */

;;SETTER
static fn convertOptsInitDefaults(ConvertOptions *opts)
{
    if (!opts)
        return;

    (*opts).videoCodec = CONVERT_VCODEC_AUTO;
    (*opts).audioCodec = CONVERT_ACODEC_AUTO;
    (*opts).maxWidth = 0u;
    (*opts).maxHeight = 0u;
    (*opts).videoBitrateBps = 0u;
    (*opts).audioBitrateBps = 192000u;
    (*opts).preserveTransform = true;
    (*opts).preserveMetadata = true;
    (*opts).stripAudio = false;
}

;;GETTER
static ConvertVideoCodec convertOptsVideoCodec(const ConvertOptions *opts)
{
    return opts ? (*opts).videoCodec : CONVERT_VCODEC_AUTO;
}

;;GETTER
static u32 convertOptsMaxWidth(const ConvertOptions *opts)
{
    return opts ? (*opts).maxWidth : 0u;
}

;;GETTER
static u32 convertOptsMaxHeight(const ConvertOptions *opts)
{
    return opts ? (*opts).maxHeight : 0u;
}

;;GETTER
static u32 convertOptsVideoBitrate(const ConvertOptions *opts)
{
    return opts ? (*opts).videoBitrateBps : 0u;
}

;;GETTER
static bool convertOptsStripAudio(const ConvertOptions *opts)
{
    return opts ? (*opts).stripAudio : false;
}

;;GETTER
static ConvertExternalCanHandleFn convertHookCanHandle(const ConvertExternalDriver *h)
{
    return h ? (*h).canHandle : nullptr;
}

;;GETTER
static ConvertExternalRunFn convertHookRun(const ConvertExternalDriver *h)
{
    return h ? (*h).run : nullptr;
}

;;GETTER
static any convertHookContext(const ConvertExternalDriver *h)
{
    return h ? (*h).context : nullptr;
}

;;GETTER
static string convertHookName(const ConvertExternalDriver *h)
{
    return (h && (*h).name) ? (*h).name : "external";
}

;;GETTER
static utf8 *convertPlanSrcBuf(ConvertPlan *p)
{
    return p ? (*p).srcContainer : nullptr;
}

;;GETTER
static utf8 *convertPlanDstBuf(ConvertPlan *p)
{
    return p ? (*p).dstContainer : nullptr;
}

;;GETTER
static utf8 *convertPlanReasonBuf(ConvertPlan *p)
{
    return p ? (*p).reason : nullptr;
}

;;SETTER
static fn convertPlanSetRoute(ConvertPlan *p, ConvertMediaKind kind, ConvertMode mode)
{
    if (!p)
        return;

    (*p).mediaKind = kind;
    (*p).mode = mode;
}

static bool convertExtEq(string a, string b)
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

static fn convertExtractExt(string path, utf8 *outExt, bytes cap)
{
    if (!outExt || cap == 0u)
        return;

    outExt[0] = '\0';
    if (!path || path[0] == '\0')
        return;

    string dot = nullptr;
    string p = path;
    while (*p != '\0') {
        if (*p == '/' || *p == '\\')
            dot = nullptr;
        else if (*p == '.')
            dot = p + 1;
        p++;
    }
    if (!dot || dot[0] == '\0')
        return;

    bytes n = 0u;
    while (dot[n] != '\0' && n + 1u < cap) {
        outExt[n] = (utf8) tolower((u8) dot[n]);
        n++;
    }
    outExt[n] = '\0';
}

static bool convertIsKnownVideoExt(string ext)
{
    return convertExtEq(ext, "mov") || convertExtEq(ext, "mp4") ||
           convertExtEq(ext, "m4v") || convertExtEq(ext, "3gp") ||
           convertExtEq(ext, "3g2") || convertExtEq(ext, "mkv") ||
           convertExtEq(ext, "webm") || convertExtEq(ext, "avi") ||
           convertExtEq(ext, "wmv") || convertExtEq(ext, "flv") ||
           convertExtEq(ext, "mxf");
}

static bool convertIsKnownAudioExt(string ext)
{
    return convertExtEq(ext, "m4a") || convertExtEq(ext, "aac") ||
           convertExtEq(ext, "wav") || convertExtEq(ext, "aiff") ||
           convertExtEq(ext, "aif") || convertExtEq(ext, "caf") ||
           convertExtEq(ext, "flac") || convertExtEq(ext, "mp3") ||
           convertExtEq(ext, "ogg") || convertExtEq(ext, "opus") ||
           convertExtEq(ext, "wma");
}

static bool convertTryExternalHook(const ConvertExternalDriver *extHook,
                                   string srcPath, string dstPath,
                                   const ConvertOptions *cfg)
{
    ConvertExternalCanHandleFn canFn = convertHookCanHandle(extHook);
    ConvertExternalRunFn runFn = convertHookRun(extHook);
    if (!canFn || !runFn)
        return false;

    return canFn(convertHookContext(extHook), srcPath, dstPath, cfg);
}

ConvertOptions ConvertOptions_default()
{
    ConvertOptions opts;
    memset(&opts, 0, sizeof(ConvertOptions));
    convertOptsInitDefaults(&opts);
    return opts;
}

bool ConvertCaps_canReadVideoExt(string ext)
{
    if (!ext || ext[0] == '\0')
        return false;

    while (*ext == '.')
        ext++;

#if defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64)
    return convertExtEq(ext, "mov") || convertExtEq(ext, "mp4") ||
           convertExtEq(ext, "m4v") || convertExtEq(ext, "3gp") ||
           convertExtEq(ext, "3g2");
#else
    return false;
#endif
}

bool ConvertCaps_canWriteVideoExt(string ext)
{
    if (!ext || ext[0] == '\0')
        return false;

    while (*ext == '.')
        ext++;

#if defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64)
    return convertExtEq(ext, "mov") || convertExtEq(ext, "mp4") ||
           convertExtEq(ext, "m4v") || convertExtEq(ext, "3gp");
#else
    return false;
#endif
}

bool ConvertCaps_canReadAudioExt(string ext)
{
    if (!ext || ext[0] == '\0')
        return false;

    while (*ext == '.')
        ext++;

#if defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64)
    return convertExtEq(ext, "m4a") || convertExtEq(ext, "aac") ||
           convertExtEq(ext, "wav") || convertExtEq(ext, "aiff") ||
           convertExtEq(ext, "aif") || convertExtEq(ext, "caf") ||
           convertExtEq(ext, "flac") || convertExtEq(ext, "mp3");
#else
    return false;
#endif
}

bool ConvertCaps_canWriteAudioExt(string ext)
{
    if (!ext || ext[0] == '\0')
        return false;

    while (*ext == '.')
        ext++;

#if defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64)
    return convertExtEq(ext, "m4a") || convertExtEq(ext, "wav") ||
           convertExtEq(ext, "aiff") || convertExtEq(ext, "aif") ||
           convertExtEq(ext, "caf");
#else
    return false;
#endif
}

bool ConvertCaps_probe(string srcPath, string dstPath,
                       const ConvertOptions *opts,
                       const ConvertExternalDriver *extHook,
                       ConvertPlan *outPlan)
{
    if (!outPlan)
        return false;

    memset(outPlan, 0, sizeof(ConvertPlan));
    utf8 *reasonBuf = convertPlanReasonBuf(outPlan);
    if (!srcPath || srcPath[0] == '\0' || !dstPath || dstPath[0] == '\0') {
        snprintf(reasonBuf, CONVERT_REASON_CAP, "%s", "source or destination path is empty");
        return false;
    }

    ConvertOptions cfg = opts ? *opts : ConvertOptions_default();
    utf8 *srcBuf = convertPlanSrcBuf(outPlan);
    utf8 *dstBuf = convertPlanDstBuf(outPlan);
    convertExtractExt(srcPath, srcBuf, CONVERT_EXT_CAP);
    convertExtractExt(dstPath, dstBuf, CONVERT_EXT_CAP);

    string srcExt = (string) srcBuf;
    string dstExt = (string) dstBuf;

    bool srcIsVid = convertIsKnownVideoExt(srcExt);
    bool dstIsVid = convertIsKnownVideoExt(dstExt);
    bool srcIsAud = convertIsKnownAudioExt(srcExt);
    bool dstIsAud = convertIsKnownAudioExt(dstExt);

    if (srcIsVid && dstIsVid) {
        bool canRead = ConvertCaps_canReadVideoExt(srcExt);
        bool canWrite = ConvertCaps_canWriteVideoExt(dstExt);
        if (canRead && canWrite) {
            ConvertVideoCodec vc = convertOptsVideoCodec(&cfg);
            bool wantsTransform = (convertOptsMaxWidth(&cfg) > 0u) ||
                                  (convertOptsMaxHeight(&cfg) > 0u) ||
                                  (convertOptsVideoBitrate(&cfg) > 0u) ||
                                  convertOptsStripAudio(&cfg) ||
                                  (vc != CONVERT_VCODEC_AUTO && vc != CONVERT_VCODEC_PASSTHROUGH);
            if (!wantsTransform && (vc == CONVERT_VCODEC_PASSTHROUGH || vc == CONVERT_VCODEC_AUTO)) {
                convertPlanSetRoute(outPlan, CONVERT_MEDIA_VIDEO, CONVERT_MODE_PASSTHROUGH);
                snprintf(reasonBuf, CONVERT_REASON_CAP,
                         "native AVFoundation passthrough remux (.%s to .%s)", srcExt, dstExt);
                return true;
            }
            convertPlanSetRoute(outPlan, CONVERT_MEDIA_VIDEO, CONVERT_MODE_TRANSCODE);
            snprintf(reasonBuf, CONVERT_REASON_CAP,
                     "native AVFoundation hardware transcode (.%s to .%s)", srcExt, dstExt);
            return true;
        }
        if (convertTryExternalHook(extHook, srcPath, dstPath, &cfg)) {
            convertPlanSetRoute(outPlan, CONVERT_MEDIA_VIDEO, CONVERT_MODE_EXTERNAL_HOOK);
            snprintf(reasonBuf, CONVERT_REASON_CAP,
                     "routed to external hook '%s' (.%s to .%s)",
                     convertHookName(extHook), srcExt, dstExt);
            return true;
        }
        convertPlanSetRoute(outPlan, CONVERT_MEDIA_VIDEO, CONVERT_MODE_UNSUPPORTED);
        snprintf(reasonBuf, CONVERT_REASON_CAP,
                 "macOS AVFoundation cannot natively convert .%s to .%s without an external hook",
                 srcExt, dstExt);
        return false;
    }

    if ((srcIsAud || srcIsVid) && dstIsAud) {
        bool canRead = srcIsVid ? ConvertCaps_canReadVideoExt(srcExt) : ConvertCaps_canReadAudioExt(srcExt);
        bool canWrite = ConvertCaps_canWriteAudioExt(dstExt);
        if (canRead && canWrite) {
            convertPlanSetRoute(outPlan, CONVERT_MEDIA_AUDIO, CONVERT_MODE_TRANSCODE);
            snprintf(reasonBuf, CONVERT_REASON_CAP,
                     "native AVFoundation audio conversion (.%s to .%s)", srcExt, dstExt);
            return true;
        }
        if (convertTryExternalHook(extHook, srcPath, dstPath, &cfg)) {
            convertPlanSetRoute(outPlan, CONVERT_MEDIA_AUDIO, CONVERT_MODE_EXTERNAL_HOOK);
            snprintf(reasonBuf, CONVERT_REASON_CAP,
                     "routed to external hook '%s' (.%s to .%s)",
                     convertHookName(extHook), srcExt, dstExt);
            return true;
        }
        convertPlanSetRoute(outPlan, CONVERT_MEDIA_AUDIO, CONVERT_MODE_UNSUPPORTED);
        snprintf(reasonBuf, CONVERT_REASON_CAP,
                 "macOS CoreAudio/AVFoundation cannot natively convert .%s to .%s",
                 srcExt, dstExt);
        return false;
    }

    if (convertTryExternalHook(extHook, srcPath, dstPath, &cfg)) {
        convertPlanSetRoute(outPlan, CONVERT_MEDIA_UNKNOWN, CONVERT_MODE_EXTERNAL_HOOK);
        snprintf(reasonBuf, CONVERT_REASON_CAP,
                 "routed to external hook '%s' (.%s to .%s)",
                 convertHookName(extHook), srcExt, dstExt);
        return true;
    }

    convertPlanSetRoute(outPlan, CONVERT_MEDIA_UNKNOWN, CONVERT_MODE_UNSUPPORTED);
    snprintf(reasonBuf, CONVERT_REASON_CAP,
             "unsupported conversion pair (.%s to .%s)", srcExt, dstExt);
    return false;
}
