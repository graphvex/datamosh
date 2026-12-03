#include "vex.h"
#include "re/type/re_type.h"
#include "convert/convert_job_internal.h"
#include "avf/avf_convert.h"
#include "nio/datamosh_memory.h"

#include <errno.h>
#include <string.h>
#include <time.h>

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ConvertJob (graphvex/datamosh/convert/convert_job.c)
 * ============================================================================
 * Asynchronous background worker executing planned media conversions without
 * blocking the UI thread. Tracks progress in [0.0, 1.0], supports cooperative
 * cancellation, and routes execution across AVFoundation passthrough remux,
 * AVFoundation hardware transcode, or an optional API-only ConvertExternalDriver.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: ConvertJob (convert/convert_job.c)
 * ============================================================================
 * Background pthread conversion job with bounded wait and cancellation.
 *
 * --CONSTRUCTORS-------------------------
 * public   ConvertJob_start      plans and launches an async ConvertJob
 *
 * --FUNCTIONS----------------------------
 * public   ConvertJob_cancel     signals cooperative cancellation
 * public   ConvertJob_wait       blocks up to timeoutMs for job completion
 * public   ConvertJob_destroy    cancels, joins thread, and frees job
 *
 * --GETTERS------------------------------
 * public   ConvertJob_state      returns current ConvertJobState
 * public   ConvertJob_progress   returns progress fraction in [0.0, 1.0]
 * public   ConvertJob_error      returns error message or empty string
 * public   ConvertJob_plan       returns resolved ConvertPlan
 * ============================================================================
 */

;;GETTER
static pthread_mutex_t *jobLockPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).lock;
}

;;GETTER
static pthread_cond_t *jobCondPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).doneCond;
}

;;GETTER
static pthread_t *jobThreadPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).thread;
}

;;GETTER
static bool jobThreadStarted(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).threadStarted;
}

;;SETTER
static fn jobSetThreadStarted(ConvertJob job, bool started)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return;

    (*x).threadStarted = started;
}

;;GETTER
static ConvertJobState jobStateRaw(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return CONVERT_JOB_FAILED;

    return (*x).state;
}

;;SETTER
static fn jobSetStateRaw(ConvertJob job, ConvertJobState st)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return;

    (*x).state = st;
}

;;GETTER
static f32 jobProgressRaw(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return 0.0f;

    return (*x).progress;
}

;;SETTER
static fn jobSetProgressRaw(ConvertJob job, f32 p)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return;

    (*x).progress = p;
}

;;GETTER
private volatile bool *jobCancelFlagPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).cancelRequested;
}

;;GETTER
static bool jobCancelRequested(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).cancelRequested;
}

;;SETTER
static fn jobSetCancelRequested(ConvertJob job, bool flag)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return;

    (*x).cancelRequested = flag;
}

;;GETTER
static string jobSrcPath(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return "";

    return (string) (*x).srcPath;
}

;;GETTER
static string jobDstPath(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return "";

    return (string) (*x).dstPath;
}

;;GETTER
static const ConvertOptions *jobOptsPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).opts;
}

;;GETTER
static const ConvertPlan *jobPlanPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).plan;
}

;;GETTER
static ConvertMode planModeOf(const ConvertPlan *p)
{
    return (*p).mode;
}

;;GETTER
static ConvertMediaKind planKindOf(const ConvertPlan *p)
{
    return (*p).mediaKind;
}

;;GETTER
static string planReasonOf(const ConvertPlan *p)
{
    return (string) (*p).reason;
}

;;GETTER
static bool jobHasExternalHook(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).hasExternalHook;
}

;;GETTER
static const ConvertExternalDriver *jobExtHookPtr(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return &(*x).extHook;
}

;;GETTER
static ConvertExternalRunFn driverRunFn(const ConvertExternalDriver *d)
{
    return (*d).run;
}

;;GETTER
static any driverContext(const ConvertExternalDriver *d)
{
    return (*d).context;
}

;;GETTER
static string jobErrorBuf(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return "";

    return (string) (*x).errorMsg;
}

;;GETTER
static utf8 *jobErrorBufMut(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).errorMsg;
}

;;GETTER
static utf8 *jobSrcPathMut(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).srcPath;
}

;;GETTER
static utf8 *jobDstPathMut(ConvertJob job)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).dstPath;
}

;;GETTER
static long timespecNsec(const struct timespec *ts)
{
    return (*ts).tv_nsec;
}

;;SETTER
static fn jobSetErrorMsg(ConvertJob job, string msg)
{
    snprintf(jobErrorBufMut(job), CONVERT_ERR_CAP, "%s", msg ? msg : "");
}

;;SETTER
private fn jobInitFields(ConvertJob job, string srcPath, string dstPath,
                         ConvertOptions opts, ConvertPlan plan,
                         const ConvertExternalDriver *extHook)
{
    ConvertJobData *x = job.pointer;

    if (!x || x == FREED)
        return;

    (*x).opts = opts;
    (*x).plan = plan;
    snprintf(jobSrcPathMut(job), CONVERT_PATH_CAP, "%s", srcPath);
    snprintf(jobDstPathMut(job), CONVERT_PATH_CAP, "%s", dstPath);
    if (extHook) {
        (*x).extHook = *extHook;
        (*x).hasExternalHook = true;
    }
}

;;SETTER
static fn timespecAddMs(struct timespec *ts, u32 timeoutMs)
{
    u64 addNs = (u64) timeoutMs * 1000000ULL;
    (*ts).tv_sec += (time_t) (addNs / 1000000000ULL);
    (*ts).tv_nsec += (long) (addNs % 1000000000ULL);
    if (timespecNsec(ts) >= 1000000000L) {
        (*ts).tv_sec += 1;
        (*ts).tv_nsec -= 1000000000L;
    }
}

static fn convertJobOnProgress(f32 progress, any ud)
{
    if (!ud)
        return;
    ConvertJob job;
    job.id = TYPE_BYTE_ARRAY;
    job.pointer = (ConvertJobData*) ud;

    f32 clamped = progress;
    if (clamped < 0.0f)
        clamped = 0.0f;
    if (clamped > 1.0f)
        clamped = 1.0f;

    pthread_mutex_lock(jobLockPtr(job));
    jobSetProgressRaw(job, clamped);
    pthread_mutex_unlock(jobLockPtr(job));
}

static any convertJobThreadMain(any arg)
{
    if (!arg)
        return nullptr;
    ConvertJob job;
    job.id = TYPE_BYTE_ARRAY;
    job.pointer = (ConvertJobData*) arg;

    pthread_mutex_lock(jobLockPtr(job));
    jobSetStateRaw(job, CONVERT_JOB_RUNNING);
    pthread_mutex_unlock(jobLockPtr(job));

    utf8 errBuf[CONVERT_ERR_CAP];
    memset(errBuf, 0, sizeof(errBuf));

    bool ok = false;
    const ConvertPlan *plan = jobPlanPtr(job);
    ConvertMode mode = planModeOf(plan);
    ConvertMediaKind kind = planKindOf(plan);

    if (mode == CONVERT_MODE_EXTERNAL_HOOK && jobHasExternalHook(job)) {
        const ConvertExternalDriver *drv = jobExtHookPtr(job);
        ConvertExternalRunFn runFn = driverRunFn(drv);
        if (runFn) {
            ok = runFn(driverContext(drv),
                       jobSrcPath(job),
                       jobDstPath(job),
                       jobOptsPtr(job),
                       convertJobOnProgress, job.pointer,
                       jobCancelFlagPtr(job),
                       errBuf, sizeof(errBuf));
        }
    } else if (kind == CONVERT_MEDIA_VIDEO) {
        bool passthrough = (mode == CONVERT_MODE_PASSTHROUGH);
        ok = AvfConvert_video(jobSrcPath(job),
                              jobDstPath(job),
                              jobOptsPtr(job), passthrough,
                              convertJobOnProgress, job.pointer,
                              jobCancelFlagPtr(job),
                              errBuf, sizeof(errBuf));
    } else if (kind == CONVERT_MEDIA_AUDIO) {
        ok = AvfConvert_audio(jobSrcPath(job),
                              jobDstPath(job),
                              jobOptsPtr(job),
                              convertJobOnProgress, job.pointer,
                              jobCancelFlagPtr(job),
                              errBuf, sizeof(errBuf));
    } else {
        snprintf(errBuf, sizeof(errBuf), "%s", planReasonOf(plan));
        ok = false;
    }

    pthread_mutex_lock(jobLockPtr(job));
    if (jobCancelRequested(job)) {
        jobSetStateRaw(job, CONVERT_JOB_CANCELLED);
        jobSetErrorMsg(job, "conversion cancelled");
    } else if (ok) {
        jobSetProgressRaw(job, 1.0f);
        jobSetStateRaw(job, CONVERT_JOB_DONE);
        jobSetErrorMsg(job, "");
    } else {
        jobSetStateRaw(job, CONVERT_JOB_FAILED);
        jobSetErrorMsg(job, errBuf[0] != '\0' ? (string) errBuf : "conversion failed");
    }
    pthread_cond_broadcast(jobCondPtr(job));
    pthread_mutex_unlock(jobLockPtr(job));
    return nullptr;
}

;;CONSTRUCTOR
ConvertJob ConvertJob_start(string srcPath, string dstPath,
                            const ConvertOptions *opts,
                            const ConvertExternalDriver *extHook)
{
    ConvertJob empty;
    empty.id = 0u;
    empty.pointer = nullptr;

    if (!srcPath || srcPath[0] == '\0' || !dstPath || dstPath[0] == '\0')
        return empty;

    ConvertPlan plan;
    bool planned = ConvertCaps_probe(srcPath, dstPath, opts, extHook, &plan);

    ConvertJobData *data = (ConvertJobData*) MemoryArena_alloc(Datamosh_arena(), TYPE_BYTE_ARRAY, sizeof(ConvertJobData));
    if (!data)
        return empty;

    memset(data, 0, sizeof(ConvertJobData));
    ConvertJob job;
    job.id = TYPE_BYTE_ARRAY;
    job.pointer = data;
    pthread_mutex_init(jobLockPtr(job), nullptr);
    pthread_cond_init(jobCondPtr(job), nullptr);
    ConvertOptions resolvedOpts = opts ? *opts : ConvertOptions_default();
    jobInitFields(job, srcPath, dstPath, resolvedOpts, plan, extHook);

    if (!planned || planModeOf(&plan) == CONVERT_MODE_UNSUPPORTED) {
        jobSetStateRaw(job, CONVERT_JOB_FAILED);
        jobSetErrorMsg(job, planReasonOf(&plan));
        return job;
    }

    jobSetStateRaw(job, CONVERT_JOB_PENDING);
    if (pthread_create(jobThreadPtr(job), nullptr, convertJobThreadMain, data) != 0) {
        jobSetStateRaw(job, CONVERT_JOB_FAILED);
        jobSetErrorMsg(job, "failed to spawn conversion worker thread");
        return job;
    }

    jobSetThreadStarted(job, true);
    return job;
}

fn ConvertJob_cancel(ConvertJob job)
{
    if (!job.pointer || job.pointer == FREED)
        return;

    jobSetCancelRequested(job, true);
}

bool ConvertJob_wait(ConvertJob job, u32 timeoutMs)
{
    if (!job.pointer || job.pointer == FREED)
        return false;

    pthread_mutex_lock(jobLockPtr(job));
    ConvertJobState st = jobStateRaw(job);
    bool finished = (st == CONVERT_JOB_DONE ||
                     st == CONVERT_JOB_CANCELLED ||
                     st == CONVERT_JOB_FAILED);
    if (!finished && jobThreadStarted(job)) {
        if (timeoutMs == 0u) {
            while (jobStateRaw(job) == CONVERT_JOB_PENDING ||
                   jobStateRaw(job) == CONVERT_JOB_RUNNING) {
                pthread_cond_wait(jobCondPtr(job), jobLockPtr(job));
            }
            finished = true;
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            timespecAddMs(&ts, timeoutMs);
            while (jobStateRaw(job) == CONVERT_JOB_PENDING ||
                   jobStateRaw(job) == CONVERT_JOB_RUNNING) {
                i32 rc = pthread_cond_timedwait(jobCondPtr(job), jobLockPtr(job), &ts);
                if (rc == ETIMEDOUT)
                    break;
            }
            st = jobStateRaw(job);
            finished = (st == CONVERT_JOB_DONE ||
                        st == CONVERT_JOB_CANCELLED ||
                        st == CONVERT_JOB_FAILED);
        }
    }
    pthread_mutex_unlock(jobLockPtr(job));
    return finished;
}

;;DECONSTRUCT
fn ConvertJob_destroy(ConvertJob *job)
{
    if (!job)
        return;

    ConvertJob handle = *job;
    if (!handle.pointer || handle.pointer == FREED)
        return;

    jobSetCancelRequested(handle, true);
    if (jobThreadStarted(handle)) {
        pthread_join(*jobThreadPtr(handle), nullptr);
        jobSetThreadStarted(handle, false);
    }

    pthread_cond_destroy(jobCondPtr(handle));
    pthread_mutex_destroy(jobLockPtr(handle));
    Object_free(*job);
}

;;GETTER
ConvertJobState ConvertJob_state(ConvertJob job)
{
    if (!job.pointer || job.pointer == FREED)
        return CONVERT_JOB_FAILED;

    pthread_mutex_lock(jobLockPtr(job));
    ConvertJobState st = jobStateRaw(job);
    pthread_mutex_unlock(jobLockPtr(job));
    return st;
}

;;GETTER
f32 ConvertJob_progress(ConvertJob job)
{
    if (!job.pointer || job.pointer == FREED)
        return 0.0f;

    pthread_mutex_lock(jobLockPtr(job));
    f32 p = jobProgressRaw(job);
    pthread_mutex_unlock(jobLockPtr(job));
    return p;
}

;;GETTER
string ConvertJob_error(ConvertJob job)
{
    if (!job.pointer || job.pointer == FREED)
        return "";

    return jobErrorBuf(job);
}

;;GETTER
ConvertPlan ConvertJob_plan(ConvertJob job)
{
    ConvertPlan empty;
    memset(&empty, 0, sizeof(ConvertPlan));
    if (!job.pointer || job.pointer == FREED)
        return empty;

    return *jobPlanPtr(job);
}
