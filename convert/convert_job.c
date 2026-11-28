#include "vex.h"
#include "convert/convert_job_internal.h"
#include "avf/avf_convert.h"
#include "nio/datamosh_memory.h"

#include <errno.h>
#include <stdio.h>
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
static pthread_mutex_t *jobLockPtr(ConvertJob *job)
{
    return &(*job).lock;
}

;;GETTER
static pthread_cond_t *jobCondPtr(ConvertJob *job)
{
    return &(*job).doneCond;
}

;;GETTER
static pthread_t *jobThreadPtr(ConvertJob *job)
{
    return &(*job).thread;
}

;;GETTER
static bool jobThreadStarted(const ConvertJob *job)
{
    return (*job).threadStarted;
}

;;SETTER
static fn jobSetThreadStarted(ConvertJob *job, bool started)
{
    (*job).threadStarted = started;
}

;;GETTER
static ConvertJobState jobStateRaw(const ConvertJob *job)
{
    return (*job).state;
}

;;SETTER
static fn jobSetStateRaw(ConvertJob *job, ConvertJobState st)
{
    (*job).state = st;
}

;;GETTER
static f32 jobProgressRaw(const ConvertJob *job)
{
    return (*job).progress;
}

;;SETTER
static fn jobSetProgressRaw(ConvertJob *job, f32 p)
{
    (*job).progress = p;
}

;;GETTER
static volatile bool *jobCancelFlagPtr(ConvertJob *job)
{
    return &(*job).cancelRequested;
}

;;GETTER
static bool jobCancelRequested(const ConvertJob *job)
{
    return (*job).cancelRequested;
}

;;SETTER
static fn jobSetCancelRequested(ConvertJob *job, bool flag)
{
    (*job).cancelRequested = flag;
}

;;GETTER
static string jobSrcPath(const ConvertJob *job)
{
    return (string) (*job).srcPath;
}

;;GETTER
static string jobDstPath(const ConvertJob *job)
{
    return (string) (*job).dstPath;
}

;;GETTER
static const ConvertOptions *jobOptsPtr(const ConvertJob *job)
{
    return &(*job).opts;
}

;;GETTER
static const ConvertPlan *jobPlanPtr(const ConvertJob *job)
{
    return &(*job).plan;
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
static bool jobHasExternalHook(const ConvertJob *job)
{
    return (*job).hasExternalHook;
}

;;GETTER
static const ConvertExternalDriver *jobExtHookPtr(const ConvertJob *job)
{
    return &(*job).extHook;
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
static string jobErrorBuf(const ConvertJob *job)
{
    return (string) (*job).errorMsg;
}

;;GETTER
static utf8 *jobErrorBufMut(ConvertJob *job)
{
    return (*job).errorMsg;
}

;;GETTER
static utf8 *jobSrcPathMut(ConvertJob *job)
{
    return (*job).srcPath;
}

;;GETTER
static utf8 *jobDstPathMut(ConvertJob *job)
{
    return (*job).dstPath;
}

;;GETTER
static long timespecNsec(const struct timespec *ts)
{
    return (*ts).tv_nsec;
}

;;SETTER
static fn jobSetErrorMsg(ConvertJob *job, string msg)
{
    snprintf(jobErrorBufMut(job), CONVERT_ERR_CAP, "%s", msg ? msg : "");
}

;;SETTER
static fn jobInitFields(ConvertJob *job, string srcPath, string dstPath,
                        ConvertOptions opts, ConvertPlan plan,
                        const ConvertExternalDriver *extHook)
{
    (*job).opts = opts;
    (*job).plan = plan;
    snprintf(jobSrcPathMut(job), CONVERT_PATH_CAP, "%s", srcPath);
    snprintf(jobDstPathMut(job), CONVERT_PATH_CAP, "%s", dstPath);
    if (extHook) {
        (*job).extHook = *extHook;
        (*job).hasExternalHook = true;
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
    ConvertJob *job = (ConvertJob*) ud;
    if (!job)
        return;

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
    ConvertJob *job = (ConvertJob*) arg;
    if (!job)
        return nullptr;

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
                       convertJobOnProgress, job,
                       jobCancelFlagPtr(job),
                       errBuf, sizeof(errBuf));
        }
    } else if (kind == CONVERT_MEDIA_VIDEO) {
        bool passthrough = (mode == CONVERT_MODE_PASSTHROUGH);
        ok = AvfConvert_video(jobSrcPath(job),
                              jobDstPath(job),
                              jobOptsPtr(job), passthrough,
                              convertJobOnProgress, job,
                              jobCancelFlagPtr(job),
                              errBuf, sizeof(errBuf));
    } else if (kind == CONVERT_MEDIA_AUDIO) {
        ok = AvfConvert_audio(jobSrcPath(job),
                              jobDstPath(job),
                              jobOptsPtr(job),
                              convertJobOnProgress, job,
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
ConvertJob *ConvertJob_start(string srcPath, string dstPath,
                             const ConvertOptions *opts,
                             const ConvertExternalDriver *extHook)
{
    if (!srcPath || srcPath[0] == '\0' || !dstPath || dstPath[0] == '\0')
        return nullptr;

    ConvertPlan plan;
    bool planned = ConvertCaps_probe(srcPath, dstPath, opts, extHook, &plan);

    ConvertJob *job = (ConvertJob*) MemoryArena_alloc(Datamosh_arena(), 0, sizeof(ConvertJob));
    if (!job)
        return nullptr;

    memset(job, 0, sizeof(ConvertJob));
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
    if (pthread_create(jobThreadPtr(job), nullptr, convertJobThreadMain, job) != 0) {
        jobSetStateRaw(job, CONVERT_JOB_FAILED);
        jobSetErrorMsg(job, "failed to spawn conversion worker thread");
        return job;
    }

    jobSetThreadStarted(job, true);
    return job;
}

fn ConvertJob_cancel(ConvertJob *job)
{
    if (!job)
        return;

    jobSetCancelRequested(job, true);
}

bool ConvertJob_wait(ConvertJob *job, u32 timeoutMs)
{
    if (!job)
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

    jobSetCancelRequested(job, true);
    if (jobThreadStarted(job)) {
        pthread_join(*jobThreadPtr(job), nullptr);
        jobSetThreadStarted(job, false);
    }

    pthread_cond_destroy(jobCondPtr(job));
    pthread_mutex_destroy(jobLockPtr(job));
    MemoryArena_free(Datamosh_arena(), job);
}

;;GETTER
ConvertJobState ConvertJob_state(const ConvertJob *job)
{
    if (!job)
        return CONVERT_JOB_FAILED;

    ConvertJob *mut = (ConvertJob*) job;
    pthread_mutex_lock(jobLockPtr(mut));
    ConvertJobState st = jobStateRaw(mut);
    pthread_mutex_unlock(jobLockPtr(mut));
    return st;
}

;;GETTER
f32 ConvertJob_progress(const ConvertJob *job)
{
    if (!job)
        return 0.0f;

    ConvertJob *mut = (ConvertJob*) job;
    pthread_mutex_lock(jobLockPtr(mut));
    f32 p = jobProgressRaw(mut);
    pthread_mutex_unlock(jobLockPtr(mut));
    return p;
}

;;GETTER
string ConvertJob_error(const ConvertJob *job)
{
    if (!job)
        return "";

    return jobErrorBuf(job);
}

;;GETTER
ConvertPlan ConvertJob_plan(const ConvertJob *job)
{
    ConvertPlan empty;
    memset(&empty, 0, sizeof(ConvertPlan));
    if (!job)
        return empty;

    return *jobPlanPtr(job);
}
