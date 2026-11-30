#include "vex.h"
#include "datamosh.h"
#include "nio/datamosh_memory.h"
#include "test/edge_exhaust.h"
#include "test/edge_matrix_vectors.h"
#include "re/nio/mem.h"
#include "re/primitive/vex-string.h"

#include <stdlib.h>
#include <string.h>

#if !defined(VEX_PLATFORM_WINDOWS_X86_64) && !defined(VEX_PLATFORM_WINDOWS_ARM64)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: DatamoshEdgeExhaust
 * ============================================================================
 * 4-tier (2 + e)^k combinatorial exhaustion, poison-value, seeded chaos, and
 * CVE memory-fault verification harness for vex/graphvex/datamosh (MediaPool,
 * MediaArena, VideoDecoder_synthetic, VideoDecoder_avf refusal paths, and
 * Datamosh_arena).
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: DatamoshEdgeExhaust (vex/graphvex/datamosh/test/edge_exhaust.c)
 * ============================================================================
 * --FUNCTIONS----------------------------
 * public   DatamoshEdgeExhaust_runAll(...) executes all 4 exhaustion tiers
 * private  dmEdgeRandU32(...)              deterministic xorshift64 PRNG
 * private  dmEdgeRunVector(...)            verifies one 5-axis feature vector
 * private  dmEdgeTestPoisonSweeps()        runs Tier 2 domain poison sweeps
 * private  dmEdgeAssertAbortWithTip(...)   fork() SIGABRT + tip: CVE death test
 * private  dmEdgeTestCveProbes()           runs Tier 4 CVE memory-fault probes
 * private  dmEdgeParseSeed(...)            parses --edge-seed CLI override
 * ============================================================================
 */

/**
 * Deterministic xorshift64* PRNG for reproducible Tier 3 chaos sampling.
 * @param state pointer to 64-bit PRNG state
 * @return next 32-bit pseudorandom value
 */
static u32 dmEdgeRandU32(u64 *state)
{
    u64 x = *state;

    if(x == 0u)
        x = 0x9E3779B97F4A7C15ull;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;

    return (u32) ((x * 0x2545F4914F6CDD1Dull) >> 32);
}

/**
 * Executes one 5-axis combinatorial vector across MediaPool, MediaArena,
 * VideoDecoder_synthetic, seek positions, and AVF refusal paths.
 * @param pool    MediaPool instance
 * @param arena   MediaArena instance
 * @param streamM stream_mode state index (0..4)
 * @param dimM    frame_dims state index (0..4)
 * @param fmtM    pixel_fmt state index (0..3)
 * @param seekM   seek_pos state index (0..4)
 * @param poolM   pool_budget state index (0..3)
 * @return true when all invariants hold
 */
static bool dmEdgeRunVector(MediaPool *pool, MediaArena *arena,
                            u8 streamM, u8 dimM, u8 fmtM, u8 seekM, u8 poolM)
{
    MediaArena_reset(arena);

    if(streamM == 2u)
    {
        if(VideoDecoder_avf("/nonexistent/datamosh_edge_missing.mp4") != nullptr)
            return false;
    }
    else if(streamM == 3u)
    {
        if(VideoDecoder_avf(nullptr) != nullptr)
            return false;
    }

    u32 w = 64u;
    u32 h = 32u;
    if(dimM == 1u)
    {
        w = 128u;
        h = 64u;
    }
    else if(dimM == 2u)
    {
        w = 0u;
        h = 0u;
    }
    else if(dimM == 3u)
    {
        w = 63u;
        h = 33u;
    }

    VideoDecoder *dec = VideoDecoder_synthetic(w, h, 30u, 8u);
    if(dimM == 2u)
    {
        if(dec != nullptr)
        {
            VideoDecoder_destroy(dec);
            return false;
        }
        return true;
    }

    if(!dec)
        return false;

    bool ok = true;
    if(seekM == 1u)
        (discard) VideoDecoder_seekUs(dec, 100000ull);
    else if(seekM == 2u)
        (discard) VideoDecoder_seekUs(dec, 999999999ull);
    else if(seekM == 4u)
        (discard) VideoDecoder_seekUs(dec, UINT64_MAX);

    MediaFrame frame;
    memset(&frame, 0, sizeof(frame));
    if(!VideoDecoder_readFrame(dec, arena, &frame) || !MediaFrame_isValid(&frame))
        ok = false;

    if(ok && !MediaPool_contains(pool, frame.data))
        ok = false;

    if(ok && fmtM == 2u)
    {
        MediaFrame nv = MediaArena_allocFrame(arena, 64u, 32u, MEDIA_PIXEL_NV12, 0u, 0u);
        if(!MediaFrame_isValid(&nv))
            ok = false;
    }

    if(ok && poolM == 1u)
    {
        MediaArena_reset(arena);
        if(MediaArena_usedBytes(arena) != 0u)
            ok = false;
    }

    VideoDecoder_destroy(dec);
    return ok;
}

/**
 * Executes Tier 2 poison-value sweeps across VideoDecoder and MediaArena.
 * @return true when all poison checks pass
 */
static bool dmEdgeTestPoisonSweeps()
{
    if(VideoDecoder_avf(nullptr) != nullptr)
        return false;

    if(VideoDecoder_avf("") != nullptr)
        return false;

    if(VideoDecoder_readFrame(nullptr, nullptr, nullptr))
        return false;

    if(VideoDecoder_seekUs(nullptr, 0u))
        return false;

    VideoDecoder_destroy(nullptr);
    return true;
}

/**
 * Forks a child under default MEMORY_FAULT_ABORT to verify double-free or
 * FREED sentinel misuse on Datamosh_arena emits FATAL MEMORY FAULT + tip:
 * and dies with SIGABRT.
 * @param useFreedSentinel true to free FREED sentinel, false to double-free block
 * @return true when child terminates with SIGABRT and expected diagnostics
 */
static bool dmEdgeAssertAbortWithTip(bool useFreedSentinel)
{
#if defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
    (discard) useFreedSentinel;
    return true;
#else
    i32 pipeFd[2] = { -1, -1 };
    if(pipe(pipeFd) != 0)
        return false;

    pid_t pid = fork();
    if(pid < 0)
    {
        close(pipeFd[0]);
        close(pipeFd[1]);
        return false;
    }

    if(pid == 0)
    {
        close(pipeFd[0]);
        (discard) dup2(pipeFd[1], STDERR_FILENO);
        close(pipeFd[1]);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);

        if(useFreedSentinel)
        {
            (discard) MemoryArena_free(Datamosh_arena(), FREED);
            _exit(0);
        }

        any blk = MemoryArena_alloc(Datamosh_arena(), 0x901u, 64u);
        any keep = MemoryArena_alloc(Datamosh_arena(), 0x901u, 64u);
        (discard) keep;
        (discard) MemoryArena_free(Datamosh_arena(), blk);
        (discard) MemoryArena_free(Datamosh_arena(), blk);
        _exit(0);
    }

    close(pipeFd[1]);

    utf8 dump[4096];
    memset(dump, 0, sizeof(dump));
    bytes total = 0u;

    while(total + 1u < sizeof(dump))
    {
        i64 n = (i64) read(pipeFd[0], dump + total, sizeof(dump) - 1u - total);
        if(n <= 0)
            break;
        total += (bytes) n;
    }

    close(pipeFd[0]);

    i32 status = 0;
    if(waitpid(pid, &status, 0) != pid)
        return false;

    if(!WIFSIGNALED(status) || WTERMSIG(status) != SIGABRT)
        return false;

    return string_contains(dump, "FATAL MEMORY FAULT")
        && string_contains(dump, "double-free")
        && string_contains(dump, "tip:");
#endif
}

/**
 * Executes Tier 4 CVE memory-fault probes on Datamosh_arena.
 * @return true when death tests, UAF checks, and scoped fault policy pass
 */
static bool dmEdgeTestCveProbes()
{
    if(Memory_faultPolicy() != MEMORY_FAULT_ABORT)
        return false;

    if(!dmEdgeAssertAbortWithTip(false) || !dmEdgeAssertAbortWithTip(true))
        return false;

    any blk = MemoryArena_alloc(Datamosh_arena(), 0x902u, 64u);
    any anchor = MemoryArena_alloc(Datamosh_arena(), 0x902u, 64u);
    if(!blk || !anchor)
    {
        (discard) MemoryArena_free(Datamosh_arena(), blk);
        (discard) MemoryArena_free(Datamosh_arena(), anchor);
        return false;
    }

    if(!MemoryArena_free(Datamosh_arena(), blk))
        return false;

    if(!Memory_isFreed(blk))
        return false;

    if(Memory_safeHeader(blk) != nullptr || Memory_type(blk) != 0u || Memory_length(blk) != 0u)
        return false;

    if(Memory_realloc(blk, 128u) != nullptr)
        return false;

    Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
    bool dfBlk = MemoryArena_free(Datamosh_arena(), blk);
    bool dfSent = MemoryArena_free(Datamosh_arena(), FREED);
    Memory_setFaultPolicy(MEMORY_FAULT_ABORT);

    if(dfBlk || dfSent || Memory_faultPolicy() != MEMORY_FAULT_ABORT)
        return false;

    if(!MemoryArena_free(Datamosh_arena(), anchor))
        return false;

    return true;
}

/**
 * Runs all 4 exhaustion tiers for vex/graphvex/datamosh.
 * @param seed deterministic PRNG seed for Tier 3 chaos sampling
 * @return true on pass
 */
bool DatamoshEdgeExhaust_runAll(u64 seed)
{
    if(!Memory_init(0u))
        return false;

    if(!dmEdgeTestCveProbes())
    {
        fprint(stderr, "DatamoshEdgeExhaust: FAIL CVE probes");
        return false;
    }

    MediaPool *pool = MediaPool(4u * 1024u * 1024u);
    if(!pool)
        return false;

    MediaArena *arena = MediaArena(pool, 2u * 1024u * 1024u);
    if(!arena)
    {
        MediaPool_destroy(pool);
        return false;
    }

    bool ok = true;

    for(u32 mask = 0u; mask < 32u && ok; mask++)
    {
        u8 a0 = (u8) ((mask >> 0u) & 1u);
        u8 a1 = (u8) ((mask >> 1u) & 1u);
        u8 a2 = (u8) ((mask >> 2u) & 1u);
        u8 a3 = (u8) ((mask >> 3u) & 1u);
        u8 a4 = (u8) ((mask >> 4u) & 1u);
        if(!dmEdgeRunVector(pool, arena, a0, a1, a2, a3, a4))
        {
            fprint(stderr, "DatamoshEdgeExhaust: FAIL 2^5 mask=", mask);
            ok = false;
        }
    }

    for(u32 i = 0u; i < EDGE_DATAMOSH_PAIRWISE_COUNT && ok; i++)
    {
        DatamoshEdgeVector v = g_datamoshEdgePairwise[i];
        if(!dmEdgeRunVector(pool, arena, v.streamModeMode, v.frameDimsMode,
                            v.pixelFmtMode, v.seekPosMode, v.poolBudgetMode))
        {
            fprint(stderr, "DatamoshEdgeExhaust: FAIL pairwise idx=", i);
            ok = false;
        }
    }

    if(ok && !dmEdgeTestPoisonSweeps())
    {
        fprint(stderr, "DatamoshEdgeExhaust: FAIL poison sweeps");
        ok = false;
    }

    u64 prng = seed;
    for(u32 i = 0u; i < 64u && ok; i++)
    {
        u8 a0 = (u8) (dmEdgeRandU32(&prng) % 5u);
        u8 a1 = (u8) (dmEdgeRandU32(&prng) % 5u);
        u8 a2 = (u8) (dmEdgeRandU32(&prng) % 4u);
        u8 a3 = (u8) (dmEdgeRandU32(&prng) % 5u);
        u8 a4 = (u8) (dmEdgeRandU32(&prng) % 4u);
        if(!dmEdgeRunVector(pool, arena, a0, a1, a2, a3, a4))
        {
            fprint(stderr, "DatamoshEdgeExhaust: FAIL chaos seed=", seed, " iter=", i);
            ok = false;
        }
    }

    MediaArena_destroy(arena);
    MediaPool_destroy(pool);

    return ok;
}

#if defined(EDGE_EXHAUST_STANDALONE)
/**
 * Parses --edge-seed <u64> from command line arguments.
 * @param argc argument count
 * @param argv argument vector
 * @return parsed seed or default seed
 */
static u64 dmEdgeParseSeed(i32 argc, utf8 **argv)
{
    u64 seed = 20261126ull;

    for(i32 i = 1; i + 1 < argc; i++)
    {
        if(string_equals(argv[i], "--edge-seed"))
            seed = (u64) strtoull(argv[i + 1], nullptr, 10);
    }

    return seed;
}

/**
 * Standalone entry point for vex/graphvex/datamosh edge exhaustion harness.
 * @param argc argument count
 * @param argv argument vector
 * @return 0 on pass, 1 on failure
 */
i32 main(i32 argc, utf8 **argv)
{
    u64 seed = dmEdgeParseSeed(argc, argv);

    if(!DatamoshEdgeExhaust_runAll(seed))
        return 1;

    print("graphvex/datamosh edge_exhaust: PASS (seed=", seed, ")");
    return 0;
}
#endif
