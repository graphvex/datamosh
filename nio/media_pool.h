#ifndef DATAMOSH_MEDIA_POOL_H
#define DATAMOSH_MEDIA_POOL_H

/**
 * pool/media_pool.h -- standalone PROT_NONE-guarded MediaPool and MediaArena
 * for decoded video frames and media buffers, completely detached from re's
 * shared CPU MemoryPool.
 */

#include "vex.h"

#define MEDIA_POOL_DEFAULT_BYTES (64u * 1024u * 1024u)
#define MEDIA_POOL_ALIGN         32u

;;CLASSNAME("MediaPixelFormat")

typedef enum MediaPixelFormat {
    MEDIA_PIXEL_RGBA8   = 0,
    MEDIA_PIXEL_NV12    = 1,
    MEDIA_PIXEL_YUV420P = 2
} MediaPixelFormat;

;;CLASSNAME("MediaFrame")
/**
 * Value handle describing a decoded video frame stored inside a MediaArena.
 *
 * u8 *data                - 32-byte aligned frame pixel storage inside MediaPool
 * bytes byteSize          - total byte size of frame payload
 * u64 ptsUs               - presentation timestamp in microseconds
 * u32 width               - frame width in pixels
 * u32 height              - frame height in pixels
 * u32 strideBytes         - row stride in bytes for primary plane
 * MediaPixelFormat format - pixel storage layout
 * u32 frameIndex          - monotonic decoded frame index
 * u32 _pad                - alignment padding to 48 bytes
 */
typedef struct MediaFrame {
    u8 *data;
    bytes byteSize;
    u64 ptsUs;
    u32 width;
    u32 height;
    u32 strideBytes;
    MediaPixelFormat format;
    u32 frameIndex;
    u32 _pad;
} MediaFrame;

typedef struct MediaPool MediaPool;
typedef struct MediaArena MediaArena;

MediaPool *MediaPool_0();
MediaPool *MediaPool_1(bytes capacityBytes);
#define MediaPool(...) CONSTRUCTOR_DISPATCH(MediaPool, __VA_ARGS__)

fn MediaPool_destroy(MediaPool *pool);

;;GETTER
bytes MediaPool_capacityBytes(const MediaPool *pool);
;;GETTER
bytes MediaPool_usedBytes(const MediaPool *pool);
;;GETTER
u64 MediaPool_exhaustionCount(const MediaPool *pool);
bool MediaPool_contains(const MediaPool *pool, const_any ptr);

MediaArena *MediaArena_1(MediaPool *pool);
MediaArena *MediaArena_2(MediaPool *pool, bytes budgetBytes);
#define MediaArena(...) CONSTRUCTOR_DISPATCH(MediaArena, __VA_ARGS__)

fn MediaArena_destroy(MediaArena *arena);
fn MediaArena_reset(MediaArena *arena);
any MediaArena_alloc(MediaArena *arena, bytes numBytes, bytes align);
MediaFrame MediaArena_allocFrame(MediaArena *arena, u32 width, u32 height,
                                 MediaPixelFormat format, u64 ptsUs, u32 frameIndex);

;;GETTER
bytes MediaArena_capacityBytes(const MediaArena *arena);
;;GETTER
bytes MediaArena_usedBytes(const MediaArena *arena);
;;GETTER
u64 MediaArena_exhaustionCount(const MediaArena *arena);

bool MediaFrame_isValid(const MediaFrame *frame);
bytes MediaPixelFormat_frameBytes(MediaPixelFormat format, u32 width, u32 height, u32 *outStride);

#endif
