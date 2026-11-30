#ifndef DATAMOSH_TEST_EDGE_MATRIX_VECTORS_H
#define DATAMOSH_TEST_EDGE_MATRIX_VECTORS_H

#include "vex.h"

#define EDGE_DATAMOSH_PAIRWISE_COUNT 36u

/**
 * Generated t=2 pairwise covering array for preset 'datamosh'.
 * Full (2+e)^k space: 2000 | 2^k core: 32 | pairwise vectors: 36.
 *
 * u8 streamModeMode - 0=off_synthetic, 1=on_valid_frames, 2=missing_path, 3=null_path, 4=corrupt_hdr
 * u8 frameDimsMode  - 0=off_64x36, 1=on_320x180, 2=zero_dims, 3=odd_dims, 4=oversize_dims
 * u8 pixelFmtMode   - 0=off_rgba8, 1=on_bgra8, 2=yuv420, 3=invalid_fmt
 * u8 seekPosMode    - 0=off_0, 1=on_mid, 2=past_end, 3=neg_ts, 4=u64_max
 * u8 poolBudgetMode - 0=off_default, 1=on_reuse, 2=exhaust_oom, 3=double_release
 */
typedef struct DatamoshEdgeVector {
    u8 streamModeMode;
    u8 frameDimsMode;
    u8 pixelFmtMode;
    u8 seekPosMode;
    u8 poolBudgetMode;
} DatamoshEdgeVector;

/**
 * Covering array of 36 t=2 pairwise vectors for preset 'datamosh'.
 */
static const DatamoshEdgeVector g_datamoshEdgePairwise[EDGE_DATAMOSH_PAIRWISE_COUNT] = {
    { 3, 3, 0, 4, 0 },
    { 3, 1, 3, 0, 1 },
    { 2, 4, 2, 3, 2 },
    { 0, 2, 1, 0, 0 },
    { 0, 4, 0, 1, 1 },
    { 1, 3, 3, 1, 2 },
    { 4, 2, 3, 4, 1 },
    { 4, 1, 1, 1, 3 },
    { 4, 0, 2, 2, 0 },
    { 1, 2, 0, 2, 2 },
    { 0, 3, 3, 3, 3 },
    { 3, 2, 2, 2, 3 },
    { 1, 0, 2, 0, 1 },
    { 0, 0, 1, 4, 2 },
    { 2, 4, 1, 2, 1 },
    { 2, 0, 0, 3, 3 },
    { 4, 3, 2, 0, 2 },
    { 1, 1, 1, 3, 2 },
    { 2, 4, 3, 0, 0 },
    { 3, 1, 2, 4, 0 },
    { 3, 0, 1, 1, 1 },
    { 2, 2, 1, 1, 2 },
    { 1, 4, 1, 0, 3 },
    { 3, 4, 3, 4, 2 },
    { 0, 1, 2, 2, 0 },
    { 2, 3, 2, 1, 0 },
    { 3, 3, 3, 3, 1 },
    { 2, 1, 0, 1, 1 },
    { 4, 2, 0, 0, 2 },
    { 3, 3, 1, 3, 0 },
    { 1, 2, 1, 4, 0 },
    { 2, 4, 1, 4, 3 },
    { 4, 4, 0, 3, 0 },
    { 3, 0, 3, 2, 3 },
    { 4, 2, 2, 3, 0 },
    { 3, 3, 3, 2, 2 }
};

#endif
