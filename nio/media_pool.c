#include "vex.h"
#include "nio/media_pool.h"
#include "nio/datamosh_memory.h"

#include <string.h>

#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
#include <sys/mman.h>
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
#include <windows.h>
#endif

struct MediaPool {
    u8 *mapping;
    bytes mappingBytes;
    u8 *payloadBase;
    bytes capacityBytes;
    bytes usedBytes;
    bytes pageSize;
    u64 exhaustionCount;
    bool live;
};

struct MediaArena {
    MediaPool *pool;
    u8 *base;
    bytes capacityBytes;
    bytes cursor;
    u64 exhaustionCount;
    bool live;
};

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: MediaPool / MediaArena (datamosh/pool/media_pool.c)
 * ============================================================================
 * Standalone virtual-memory pool for decoded video frames and media buffers.
 * Brackets the payload region with inaccessible PROT_NONE guard pages so
 * runaway frame writes fault immediately instead of corrupting re CPU arenas
 * or graphvex UI pools.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: MediaPool, MediaArena (pool/media_pool.c)
 * ============================================================================
 * Guard-paged media memory pool and bump/reset frame arena.
 * ============================================================================
 */

;;GETTER
static u8 *MediaPool_mapping(const MediaPool *p)
{
    return p ? (*p).mapping : nullptr;
}
;;SETTER
static fn MediaPool_setMapping(MediaPool *p, u8 *m)
{
    if (p)
        (*p).mapping = m;
}
;;GETTER
static bytes MediaPool_mappingBytes(const MediaPool *p)
{
    return p ? (*p).mappingBytes : 0u;
}
;;SETTER
static fn MediaPool_setMappingBytes(MediaPool *p, bytes b)
{
    if (p)
        (*p).mappingBytes = b;
}
;;GETTER
static u8 *MediaPool_payloadBase(const MediaPool *p)
{
    return p ? (*p).payloadBase : nullptr;
}
;;SETTER
static fn MediaPool_setPayloadBase(MediaPool *p, u8 *b)
{
    if (p)
        (*p).payloadBase = b;
}
;;SETTER
static fn MediaPool_setCapacityBytes(MediaPool *p, bytes b)
{
    if (p)
        (*p).capacityBytes = b;
}
;;SETTER
static fn MediaPool_setUsedBytes(MediaPool *p, bytes b)
{
    if (p)
        (*p).usedBytes = b;
}
;;SETTER
static fn MediaPool_setPageSize(MediaPool *p, bytes b)
{
    if (p)
        (*p).pageSize = b;
}
;;SETTER
static fn MediaPool_setExhaustionCount(MediaPool *p, u64 c)
{
    if (p)
        (*p).exhaustionCount = c;
}
;;GETTER
static bool MediaPool_live(const MediaPool *p)
{
    return p ? (*p).live : false;
}
;;SETTER
static fn MediaPool_setLive(MediaPool *p, bool v)
{
    if (p)
        (*p).live = v;
}

;;GETTER
static MediaPool *MediaArena_poolField(const MediaArena *a)
{
    return a ? (*a).pool : nullptr;
}
;;SETTER
static fn MediaArena_setPoolField(MediaArena *a, MediaPool *p)
{
    if (a)
        (*a).pool = p;
}
;;GETTER
static u8 *MediaArena_baseField(const MediaArena *a)
{
    return a ? (*a).base : nullptr;
}
;;SETTER
static fn MediaArena_setBaseField(MediaArena *a, u8 *b)
{
    if (a)
        (*a).base = b;
}
;;SETTER
static fn MediaArena_setCapacityField(MediaArena *a, bytes b)
{
    if (a)
        (*a).capacityBytes = b;
}
;;GETTER
static bytes MediaArena_cursorField(const MediaArena *a)
{
    return a ? (*a).cursor : 0u;
}
;;SETTER
static fn MediaArena_setCursorField(MediaArena *a, bytes c)
{
    if (a)
        (*a).cursor = c;
}
;;SETTER
static fn MediaArena_setExhaustionField(MediaArena *a, u64 c)
{
    if (a)
        (*a).exhaustionCount = c;
}
;;GETTER
static bool MediaArena_liveField(const MediaArena *a)
{
    return a ? (*a).live : false;
}
;;SETTER
static fn MediaArena_setLiveField(MediaArena *a, bool v)
{
    if (a)
        (*a).live = v;
}

static bytes mpRoundUp(bytes n, bytes align) {
    bytes mask = align - 1u;
    if (n > SIZE_MAX - mask)
        return 0u;
    return (n + mask) & ~mask;
}

static fn mpScrubZero(u8 *ptr, bytes len) {
    volatile u8 *v = (volatile u8*) ptr;
    for (bytes i = 0u; i < len; i++)
        v[i] = 0u;
}

;;CONSTRUCTOR
/**
 * Allocates a standalone guard-paged MediaPool with capacityBytes usable bytes.
 * @param capacityBytes usable byte capacity (> 0, rounded to OS page size)
 * @return owned MediaPool pointer, or nullptr on failure
 */
MediaPool *MediaPool_1(bytes capacityBytes)
{
    bytes req = capacityBytes > 0u ? capacityBytes : MEDIA_POOL_DEFAULT_BYTES;
    bytes page = (bytes) MEMORY_PAGE_SIZE;
    bytes alignedCap = mpRoundUp(req, page);
    if (alignedCap == 0u || alignedCap > SIZE_MAX - (2u * page))
        return nullptr;
    bytes totalLen = alignedCap + (2u * page);

    u8 *mapBase = nullptr;
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
    any raw = mmap(nullptr, totalLen, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (raw == MAP_FAILED)
        return nullptr;
    mapBase = (u8*) raw;
    if (mprotect(mapBase, page, PROT_NONE) != 0 ||
        mprotect(mapBase + page + alignedCap, page, PROT_NONE) != 0) {
        (discard) munmap(mapBase, totalLen);
        return nullptr;
    }
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
    any raw = VirtualAlloc(nullptr, (SIZE_T) totalLen, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (raw == nullptr)
        return nullptr;
    mapBase = (u8*) raw;
    DWORD oldProt = 0;
    if (!VirtualProtect(mapBase, (SIZE_T) page, PAGE_NOACCESS, &oldProt) ||
        !VirtualProtect(mapBase + page + alignedCap, (SIZE_T) page, PAGE_NOACCESS, &oldProt)) {
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
        return nullptr;
    }
#else
    return nullptr;
#endif

    MediaPool *pool = (MediaPool*) MemoryArena_alloc(Datamosh_arena(), 0, sizeof(MediaPool));
    if (pool == nullptr) {
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
        (discard) munmap(mapBase, totalLen);
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
#endif
        return nullptr;
    }
    memset(pool, 0, sizeof(MediaPool));
    MediaPool_setMapping(pool, mapBase);
    MediaPool_setMappingBytes(pool, totalLen);
    MediaPool_setPayloadBase(pool, mapBase + page);
    MediaPool_setCapacityBytes(pool, alignedCap);
    MediaPool_setUsedBytes(pool, 0u);
    MediaPool_setPageSize(pool, page);
    MediaPool_setExhaustionCount(pool, 0u);
    MediaPool_setLive(pool, true);
    return pool;
}

;;CONSTRUCTOR
/**
 * Allocates a standalone guard-paged MediaPool with the default 64 MB budget.
 * @return owned MediaPool pointer, or nullptr on failure
 */
MediaPool *MediaPool_0()
{
    return MediaPool_1(MEDIA_POOL_DEFAULT_BYTES);
}

;;DECONSTRUCT
fn MediaPool_destroy(MediaPool *pool) {
    if (!pool)
        return;
    u8 *mapBase = MediaPool_mapping(pool);
    bytes totalLen = MediaPool_mappingBytes(pool);
    u8 *payload = MediaPool_payloadBase(pool);
    bytes used = MediaPool_usedBytes(pool);
    if (MediaPool_live(pool) && payload && used > 0u)
        mpScrubZero(payload, used);
    MediaPool_setLive(pool, false);
    if (mapBase && totalLen > 0u) {
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
        (discard) munmap(mapBase, totalLen);
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
#endif
    }
    MemoryArena_free(Datamosh_arena(), pool);
}

;;GETTER
bytes MediaPool_capacityBytes(const MediaPool *pool)
{
    return pool ? (*pool).capacityBytes : 0u;
}

;;GETTER
bytes MediaPool_usedBytes(const MediaPool *pool)
{
    return pool ? (*pool).usedBytes : 0u;
}

;;GETTER
u64 MediaPool_exhaustionCount(const MediaPool *pool)
{
    return pool ? (*pool).exhaustionCount : 0u;
}

bool MediaPool_contains(const MediaPool *pool, const_any ptr) {
    if (!pool || !MediaPool_live(pool) || ptr == nullptr)
        return false;
    const u8 *base = MediaPool_payloadBase(pool);
    const u8 *p = (const u8*) ptr;
    return p >= base && p < base + MediaPool_capacityBytes(pool);
}

;;CONSTRUCTOR
/**
 * Carves a MediaArena of budgetBytes from pool (0 uses all remaining capacity).
 * @param pool        owning MediaPool
 * @param budgetBytes byte budget for this arena (0 = remaining pool capacity)
 * @return owned MediaArena pointer, or nullptr on exhaustion
 */
MediaArena *MediaArena_2(MediaPool *pool, bytes budgetBytes)
{
    if (!pool || !MediaPool_live(pool))
        return nullptr;
    bytes cap = MediaPool_capacityBytes(pool);
    bytes used = MediaPool_usedBytes(pool);
    if (used >= cap) {
        MediaPool_setExhaustionCount(pool, MediaPool_exhaustionCount(pool) + 1u);
        return nullptr;
    }
    bytes avail = cap - used;
    bytes want = budgetBytes == 0u ? avail : mpRoundUp(budgetBytes, MEDIA_POOL_ALIGN);
    if (want == 0u || want > avail) {
        MediaPool_setExhaustionCount(pool, MediaPool_exhaustionCount(pool) + 1u);
        return nullptr;
    }

    MediaArena *arena = (MediaArena*) MemoryArena_alloc(Datamosh_arena(), 0, sizeof(MediaArena));
    if (!arena)
        return nullptr;
    memset(arena, 0, sizeof(MediaArena));
    MediaArena_setPoolField(arena, pool);
    MediaArena_setBaseField(arena, MediaPool_payloadBase(pool) + used);
    MediaArena_setCapacityField(arena, want);
    MediaArena_setCursorField(arena, 0u);
    MediaArena_setExhaustionField(arena, 0u);
    MediaArena_setLiveField(arena, true);
    MediaPool_setUsedBytes(pool, used + want);
    return arena;
}

;;CONSTRUCTOR
MediaArena *MediaArena_1(MediaPool *pool)
{
    return MediaArena_2(pool, 0u);
}

;;DECONSTRUCT
fn MediaArena_destroy(MediaArena *arena) {
    if (!arena)
        return;
    MediaPool *pool = MediaArena_poolField(arena);
    if (pool && MediaPool_live(pool) && MediaArena_baseField(arena) && MediaArena_cursorField(arena) > 0u)
        mpScrubZero(MediaArena_baseField(arena), MediaArena_cursorField(arena));
    MediaArena_setLiveField(arena, false);
    MemoryArena_free(Datamosh_arena(), arena);
}

fn MediaArena_reset(MediaArena *arena) {
    if (!arena || !MediaArena_liveField(arena))
        return;
    MediaArena_setCursorField(arena, 0u);
}

any MediaArena_alloc(MediaArena *arena, bytes numBytes, bytes align) {
    if (!arena || !MediaArena_liveField(arena) || numBytes == 0u)
        return nullptr;
    bytes a = align < MEDIA_POOL_ALIGN ? MEDIA_POOL_ALIGN : align;
    if ((a & (a - 1u)) != 0u)
        a = MEDIA_POOL_ALIGN;
    bytes cur = mpRoundUp(MediaArena_cursorField(arena), a);
    bytes alignedLen = mpRoundUp(numBytes, MEDIA_POOL_ALIGN);
    if (cur == 0u && MediaArena_cursorField(arena) != 0u)
        return nullptr;
    if (alignedLen == 0u || cur > MediaArena_capacityBytes(arena) ||
        alignedLen > MediaArena_capacityBytes(arena) - cur) {
        MediaArena_setExhaustionField(arena, MediaArena_exhaustionCount(arena) + 1u);
        return nullptr;
    }
    u8 *ptr = MediaArena_baseField(arena) + cur;
    memset(ptr, 0, alignedLen);
    MediaArena_setCursorField(arena, cur + alignedLen);
    return (any) ptr;
}

bytes MediaPixelFormat_frameBytes(MediaPixelFormat format, u32 width, u32 height, u32 *outStride) {
    if (width == 0u || height == 0u) {
        if (outStride)
            *outStride = 0u;
        return 0u;
    }
    switch (format) {
        case MEDIA_PIXEL_RGBA8: {
            u32 stride = width * 4u;
            if (outStride)
                *outStride = stride;
            return (bytes) stride * (bytes) height;
        }
        case MEDIA_PIXEL_NV12:
        case MEDIA_PIXEL_YUV420P: {
            u32 stride = width;
            if (outStride)
                *outStride = stride;
            bytes yBytes = (bytes) width * (bytes) height;
            bytes uvBytes = ((bytes) ((width + 1u) / 2u) * (bytes) ((height + 1u) / 2u)) * 2u;
            return yBytes + uvBytes;
        }
        default:
            if (outStride)
                *outStride = 0u;
            return 0u;
    }
}

MediaFrame MediaArena_allocFrame(MediaArena *arena, u32 width, u32 height,
                                 MediaPixelFormat format, u64 ptsUs, u32 frameIndex) {
    MediaFrame out;
    memset(&out, 0, sizeof(out));
    u32 stride = 0u;
    bytes total = MediaPixelFormat_frameBytes(format, width, height, &stride);
    if (total == 0u)
        return out;
    u8 *buf = (u8*) MediaArena_alloc(arena, total, MEDIA_POOL_ALIGN);
    if (!buf)
        return out;
    out.data = buf;
    out.byteSize = total;
    out.ptsUs = ptsUs;
    out.width = width;
    out.height = height;
    out.strideBytes = stride;
    out.format = format;
    out.frameIndex = frameIndex;
    return out;
}

;;GETTER
static u8 *MediaFrame_dataField(const MediaFrame *frame)
{
    return frame ? (*frame).data : nullptr;
}
;;GETTER
static u32 MediaFrame_widthField(const MediaFrame *frame)
{
    return frame ? (*frame).width : 0u;
}
;;GETTER
static u32 MediaFrame_heightField(const MediaFrame *frame)
{
    return frame ? (*frame).height : 0u;
}
;;GETTER
static bytes MediaFrame_byteSizeField(const MediaFrame *frame)
{
    return frame ? (*frame).byteSize : 0u;
}

bool MediaFrame_isValid(const MediaFrame *frame) {
    return MediaFrame_dataField(frame) != nullptr &&
           MediaFrame_widthField(frame) > 0u &&
           MediaFrame_heightField(frame) > 0u &&
           MediaFrame_byteSizeField(frame) > 0u;
}

;;GETTER
bytes MediaArena_capacityBytes(const MediaArena *arena)
{
    return arena ? (*arena).capacityBytes : 0u;
}

;;GETTER
bytes MediaArena_usedBytes(const MediaArena *arena)
{
    return arena ? (*arena).cursor : 0u;
}

;;GETTER
u64 MediaArena_exhaustionCount(const MediaArena *arena)
{
    return arena ? (*arena).exhaustionCount : 0u;
}
