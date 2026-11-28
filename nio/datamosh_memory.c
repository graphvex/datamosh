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

static MemoryArena *s_datamoshArena = nullptr;
static MediaPool *s_mediaPool = nullptr;
static MediaArena *s_mediaArena = nullptr;

/** Lazily create and return datamosh's metadata MemoryArena. */
MemoryArena *Datamosh_arena() {
    if (s_datamoshArena == nullptr)
        s_datamoshArena = MemoryArena();
    return s_datamoshArena;
}

/** Lazily create and return datamosh's standalone guard-paged MediaPool. */
MediaPool *Datamosh_mediaPool() {
    if (s_mediaPool == nullptr)
        s_mediaPool = MediaPool(MEDIA_POOL_DEFAULT_BYTES);
    return s_mediaPool;
}

/** Lazily create and return datamosh's default MediaArena. */
MediaArena *Datamosh_mediaArena() {
    if (s_mediaArena == nullptr) {
        MediaPool *pool = Datamosh_mediaPool();
        if (pool != nullptr)
            s_mediaArena = MediaArena(pool);
    }
    return s_mediaArena;
}

/** Destroy datamosh's standalone MediaArena, MediaPool, and metadata arena. */
fn Datamosh_shutdown() {
    if (s_mediaArena != nullptr) {
        MediaArena_destroy(s_mediaArena);
        s_mediaArena = nullptr;
    }
    if (s_mediaPool != nullptr) {
        MediaPool_destroy(s_mediaPool);
        s_mediaPool = nullptr;
    }
    if (s_datamoshArena != nullptr) {
        MemoryArena_destroy(s_datamoshArena);
        s_datamoshArena = nullptr;
    }
}
