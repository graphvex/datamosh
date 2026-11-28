#ifndef DATAMOSH_NIO_MEMORY_H
#define DATAMOSH_NIO_MEMORY_H

/**
 * nio/datamosh_memory.h -- lazy domain memory owners for datamosh.
 * Separates small metadata (Datamosh_arena) from the standalone guard-paged
 * MediaPool / MediaArena used for decoded video frames.
 */

#include "vex.h"
#include "nio/mem.h"
#include "nio/media_pool.h"

MemoryArena *Datamosh_arena();
MediaPool *Datamosh_mediaPool();
MediaArena *Datamosh_mediaArena();
fn Datamosh_shutdown();

#endif
