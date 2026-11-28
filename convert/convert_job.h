#ifndef GRAPHVEX_DATAMOSH_CONVERT_JOB_H
#define GRAPHVEX_DATAMOSH_CONVERT_JOB_H

/**
 * convert/convert_job.h -- asynchronous background streaming conversion job
 * with atomic progress reporting, cooperative cancellation, and atomic temp
 * file replacement.
 */

#include "vex.h"
#include "convert/convert_caps.h"

;;CLASSNAME("ConvertJobState")

typedef enum ConvertJobState {
    CONVERT_JOB_PENDING   = 0u,
    CONVERT_JOB_RUNNING   = 1u,
    CONVERT_JOB_DONE      = 2u,
    CONVERT_JOB_CANCELLED = 3u,
    CONVERT_JOB_FAILED    = 4u,
} ConvertJobState;

;;CLASSNAME("ConvertJob")

typedef struct ConvertJob ConvertJob;

ConvertJob *ConvertJob_start(string srcPath, string dstPath,
                             const ConvertOptions *opts,
                             const ConvertExternalDriver *extHook);

fn ConvertJob_cancel(ConvertJob *job);
bool ConvertJob_wait(ConvertJob *job, u32 timeoutMs);
fn ConvertJob_destroy(ConvertJob *job);

;;GETTER
ConvertJobState ConvertJob_state(const ConvertJob *job);
;;GETTER
f32 ConvertJob_progress(const ConvertJob *job);
;;GETTER
string ConvertJob_error(const ConvertJob *job);
;;GETTER
ConvertPlan ConvertJob_plan(const ConvertJob *job);

#endif
