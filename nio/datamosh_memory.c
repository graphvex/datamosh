#include "vex.h"
#include "nio/datamosh_memory.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: DatamoshMemory (graphvex/datamosh/nio/datamosh_memory.c)
 * ============================================================================
 * Owns datamosh's lazy CPU metadata MemoryArena and its standalone guard-paged
 * MediaPool / MediaArena for decoded video frames and streams.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: DatamoshMemory (nio/datamosh_memory)
 * ============================================================================
 * Lazily initializes and destroys datamosh's metadata arena and standalone
 * MediaPool / MediaArena.
 * ============================================================================
 */

private MemoryArena *s_datamoshArena = nullptr;
private MediaPool s_mediaPool = { 0u, nullptr };
private MediaArena s_mediaArena = { 0u, nullptr };

/** Lazily create and return datamosh's metadata MemoryArena. */
MemoryArena *Datamosh_arena()
{
    if (!s_datamoshArena)
        s_datamoshArena = MemoryArena();

    return s_datamoshArena;
}

/** Lazily create and return datamosh's standalone guard-paged MediaPool. */
MediaPool Datamosh_mediaPool()
{
    if (!s_mediaPool.pointer || s_mediaPool.pointer == FREED)
        s_mediaPool = MediaPool(MEDIA_POOL_DEFAULT_BYTES);

    return s_mediaPool;
}

/** Lazily create and return datamosh's default MediaArena. */
MediaArena Datamosh_mediaArena()
{
    if (!s_mediaArena.pointer || s_mediaArena.pointer == FREED) {
        MediaPool pool = Datamosh_mediaPool();
        if (pool.pointer && pool.pointer != FREED)
            s_mediaArena = MediaArena(pool);
    }

    return s_mediaArena;
}

/** Destroy datamosh's standalone MediaArena, MediaPool, and metadata arena. */
fn Datamosh_shutdown()
{
    if (s_mediaArena.pointer && s_mediaArena.pointer != FREED)
        MediaArena_destroy(&s_mediaArena);

    if (s_mediaPool.pointer && s_mediaPool.pointer != FREED)
        MediaPool_destroy(&s_mediaPool);

    if (s_datamoshArena) {
        MemoryArena_destroy(s_datamoshArena);
        s_datamoshArena = nullptr;
    }
}
