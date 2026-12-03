#include "vex.h"
#include "re/type/re_type.h"
#include "nio/media_pool_internal.h"
#include "nio/datamosh_memory.h"

#include <string.h>

#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
#include <sys/mman.h>
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
#include <windows.h>
#endif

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
private u8 *MediaPool_mapping(MediaPool p)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).mapping;
}

;;SETTER
private fn MediaPool_setMapping(MediaPool p, u8 *m)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).mapping = m;
}

;;GETTER
private bytes MediaPool_mappingBytes(MediaPool p)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).mappingBytes;
}

;;SETTER
private fn MediaPool_setMappingBytes(MediaPool p, bytes b)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).mappingBytes = b;
}

;;GETTER
private u8 *MediaPool_payloadBase(MediaPool p)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).payloadBase;
}

;;SETTER
private fn MediaPool_setPayloadBase(MediaPool p, u8 *b)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).payloadBase = b;
}

;;SETTER
private fn MediaPool_setCapacityBytes(MediaPool p, bytes b)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).capacityBytes = b;
}

;;SETTER
private fn MediaPool_setUsedBytes(MediaPool p, bytes b)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).usedBytes = b;
}

;;SETTER
private fn MediaPool_setPageSize(MediaPool p, bytes b)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).pageSize = b;
}

;;SETTER
private fn MediaPool_setExhaustionCount(MediaPool p, u64 c)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).exhaustionCount = c;
}

;;GETTER
private bool MediaPool_live(MediaPool p)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).live;
}

;;SETTER
private fn MediaPool_setLive(MediaPool p, bool v)
{
    MediaPoolData *x = p.pointer;

    if (!x || x == FREED)
        return;

    (*x).live = v;
}

;;GETTER
private MediaPool MediaArena_poolField(MediaArena a)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED) {
        MediaPool empty;
        empty.id = 0u;
        empty.pointer = nullptr;
        return empty;
    }

    return (*x).pool;
}

;;SETTER
private fn MediaArena_setPoolField(MediaArena a, MediaPool p)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).pool = p;
}

;;GETTER
private u8 *MediaArena_baseField(MediaArena a)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return nullptr;

    return (*x).base;
}

;;SETTER
private fn MediaArena_setBaseField(MediaArena a, u8 *b)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).base = b;
}

;;SETTER
private fn MediaArena_setCapacityField(MediaArena a, bytes b)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).capacityBytes = b;
}

;;GETTER
private bytes MediaArena_cursorField(MediaArena a)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).cursor;
}

;;SETTER
private fn MediaArena_setCursorField(MediaArena a, bytes c)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).cursor = c;
}

;;SETTER
private fn MediaArena_setExhaustionField(MediaArena a, u64 c)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).exhaustionCount = c;
}

;;GETTER
private bool MediaArena_liveField(MediaArena a)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return false;

    return (*x).live;
}

;;SETTER
private fn MediaArena_setLiveField(MediaArena a, bool v)
{
    MediaArenaData *x = a.pointer;

    if (!x || x == FREED)
        return;

    (*x).live = v;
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
MediaPool MediaPool_1(bytes capacityBytes)
{
    MediaPool empty;
    empty.id = 0u;
    empty.pointer = nullptr;

    bytes req = capacityBytes > 0u ? capacityBytes : MEDIA_POOL_DEFAULT_BYTES;
    bytes page = (bytes) MEMORY_PAGE_SIZE;
    bytes alignedCap = mpRoundUp(req, page);
    if (alignedCap == 0u || alignedCap > SIZE_MAX - (2u * page))
        return empty;
    bytes totalLen = alignedCap + (2u * page);

    u8 *mapBase = nullptr;
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
    any raw = mmap(nullptr, totalLen, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (raw == MAP_FAILED)
        return empty;
    mapBase = (u8*) raw;
    if (mprotect(mapBase, page, PROT_NONE) != 0 ||
        mprotect(mapBase + page + alignedCap, page, PROT_NONE) != 0) {
        (discard) munmap(mapBase, totalLen);
        return empty;
    }
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
    any raw = VirtualAlloc(nullptr, (SIZE_T) totalLen, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (raw == nullptr)
        return empty;
    mapBase = (u8*) raw;
    DWORD oldProt = 0;
    if (!VirtualProtect(mapBase, (SIZE_T) page, PAGE_NOACCESS, &oldProt) ||
        !VirtualProtect(mapBase + page + alignedCap, (SIZE_T) page, PAGE_NOACCESS, &oldProt)) {
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
        return empty;
    }
#else
    return empty;
#endif

    MediaPoolData *data = (MediaPoolData*) MemoryArena_alloc(Datamosh_arena(), TYPE_BYTE_ARRAY, sizeof(MediaPoolData));
    if (!data) {
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
        (discard) munmap(mapBase, totalLen);
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
#endif
        return empty;
    }
        memset(data, 0, sizeof(MediaPoolData));
    MediaPool pool;
    pool.id = TYPE_BYTE_ARRAY;
    pool.pointer = data;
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
MediaPool MediaPool_0()
{
    return MediaPool_1(MEDIA_POOL_DEFAULT_BYTES);
}

;;DECONSTRUCT
fn MediaPool_destroy(MediaPool *pool) {
    if (!pool)
        return;
    MediaPool handle = *pool;
    if (!handle.pointer || handle.pointer == FREED)
        return;
    u8 *mapBase = MediaPool_mapping(handle);
    bytes totalLen = MediaPool_mappingBytes(handle);
    u8 *payload = MediaPool_payloadBase(handle);
    bytes used = MediaPool_usedBytes(handle);
    if (MediaPool_live(handle) && payload && used > 0u)
        mpScrubZero(payload, used);
    MediaPool_setLive(handle, false);
    if (mapBase && totalLen > 0u) {
#if defined(VEX_PLATFORM_APPLE) || defined(VEX_PLATFORM_APPLE_SILICON) || defined(VEX_PLATFORM_APPLE_X86_64) || defined(VEX_PLATFORM_LINUX_X86_64) || defined(VEX_PLATFORM_LINUX_ARM64)
        (discard) munmap(mapBase, totalLen);
#elif defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
        (discard) VirtualFree(mapBase, 0, MEM_RELEASE);
#endif
    }
    Object_free(*pool);
}

;;GETTER
bytes MediaPool_capacityBytes(MediaPool pool)
{
    MediaPoolData *x = pool.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).capacityBytes;
}

;;GETTER
bytes MediaPool_usedBytes(MediaPool pool)
{
    MediaPoolData *x = pool.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).usedBytes;
}

;;GETTER
u64 MediaPool_exhaustionCount(MediaPool pool)
{
    MediaPoolData *x = pool.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).exhaustionCount;
}

bool MediaPool_contains(MediaPool pool, const_any ptr) {
    if (!pool.pointer || pool.pointer == FREED || !MediaPool_live(pool) || ptr == nullptr)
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
MediaArena MediaArena_2(MediaPool pool, bytes budgetBytes)
{
    MediaArena empty;
    empty.id = 0u;
    empty.pointer = nullptr;

    if (!pool.pointer || pool.pointer == FREED || !MediaPool_live(pool))
        return empty;
    bytes cap = MediaPool_capacityBytes(pool);
    bytes used = MediaPool_usedBytes(pool);
    if (used >= cap) {
        MediaPool_setExhaustionCount(pool, MediaPool_exhaustionCount(pool) + 1u);
        return empty;
    }
    bytes avail = cap - used;
    bytes want = budgetBytes == 0u ? avail : mpRoundUp(budgetBytes, MEDIA_POOL_ALIGN);
    if (want == 0u || want > avail) {
        MediaPool_setExhaustionCount(pool, MediaPool_exhaustionCount(pool) + 1u);
        return empty;
    }

    MediaArenaData *data = (MediaArenaData*) MemoryArena_alloc(Datamosh_arena(), TYPE_BYTE_ARRAY, sizeof(MediaArenaData));
    if (!data)
        return empty;
    memset(data, 0, sizeof(MediaArenaData));
    MediaArena arena;
    arena.id = TYPE_BYTE_ARRAY;
    arena.pointer = data;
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
MediaArena MediaArena_1(MediaPool pool)
{
    return MediaArena_2(pool, 0u);
}

;;DECONSTRUCT
fn MediaArena_destroy(MediaArena *arena) {
    if (!arena)
        return;
    MediaArena handle = *arena;
    if (!handle.pointer || handle.pointer == FREED)
        return;
    MediaPool pool = MediaArena_poolField(handle);
    if (pool.pointer && pool.pointer != FREED && MediaPool_live(pool) && MediaArena_baseField(handle) && MediaArena_cursorField(handle) > 0u)
        mpScrubZero(MediaArena_baseField(handle), MediaArena_cursorField(handle));
    MediaArena_setLiveField(handle, false);
    Object_free(*arena);
}

fn MediaArena_reset(MediaArena arena) {
    if (!arena.pointer || arena.pointer == FREED || !MediaArena_liveField(arena))
        return;
    MediaArena_setCursorField(arena, 0u);
}

any MediaArena_alloc(MediaArena arena, bytes numBytes, bytes align) {
    if (!arena.pointer || arena.pointer == FREED || !MediaArena_liveField(arena) || numBytes == 0u)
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

MediaFrame MediaArena_allocFrame(MediaArena arena, u32 width, u32 height,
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
bytes MediaArena_capacityBytes(MediaArena arena)
{
    MediaArenaData *x = arena.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).capacityBytes;
}

;;GETTER
bytes MediaArena_usedBytes(MediaArena arena)
{
    MediaArenaData *x = arena.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).cursor;
}

;;GETTER
u64 MediaArena_exhaustionCount(MediaArena arena)
{
    MediaArenaData *x = arena.pointer;

    if (!x || x == FREED)
        return 0u;

    return (*x).exhaustionCount;
}
