#ifndef DATAMOSH_MEDIA_POOL_INTERNAL_H
#define DATAMOSH_MEDIA_POOL_INTERNAL_H

#include "nio/media_pool.h"

/**
 * Backing storage for MediaPool.
 *
 * u8 *mapping         - mmap/VirtualAlloc base including guard pages
 * bytes mappingBytes  - total mapped byte length
 * u8 *payloadBase     - usable payload region base
 * bytes capacityBytes - usable payload byte capacity
 * bytes usedBytes     - carved arena byte count
 * bytes pageSize      - OS guard page size
 * u64 exhaustionCount - allocation refusal counter
 * bool live           - true while mapping is active
 */
struct MediaPoolData {
    u8 *mapping;
    bytes mappingBytes;
    u8 *payloadBase;
    bytes capacityBytes;
    bytes usedBytes;
    bytes pageSize;
    u64 exhaustionCount;
    bool live;
};

/**
 * Backing storage for MediaArena.
 *
 * MediaPool pool      - owning MediaPool handle
 * u8 *base            - arena slice base inside MediaPool
 * bytes capacityBytes - arena byte budget
 * bytes cursor        - bump allocation offset
 * u64 exhaustionCount - allocation refusal counter
 * bool live           - true while arena is active
 */
struct MediaArenaData {
    MediaPool pool;
    u8 *base;
    bytes capacityBytes;
    bytes cursor;
    u64 exhaustionCount;
    bool live;
};

#endif
