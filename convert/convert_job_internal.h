#ifndef GRAPHVEX_DATAMOSH_CONVERT_JOB_INTERNAL_H
#define GRAPHVEX_DATAMOSH_CONVERT_JOB_INTERNAL_H

/** convert/convert_job_internal.h -- private ConvertJob layout. */

#include "convert/convert_job.h"

#include <pthread.h>

#define CONVERT_PATH_CAP 1024u
#define CONVERT_ERR_CAP  256u

typedef struct ConvertJob {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t doneCond;
    bool threadStarted;
    bool hasExternalHook;
    volatile bool cancelRequested;
    ConvertJobState state;
    f32 progress;
    ConvertOptions opts;
    ConvertPlan plan;
    ConvertExternalDriver extHook;
    utf8 srcPath[CONVERT_PATH_CAP];
    utf8 dstPath[CONVERT_PATH_CAP];
    utf8 errorMsg[CONVERT_ERR_CAP];
} ConvertJob;

#endif
