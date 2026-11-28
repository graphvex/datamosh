/**
 * Automated headless owner test for graphvex/datamosh.
 * Proves standalone guard-paged MediaPool/MediaArena isolation and
 * VideoDecoder_synthetic frame decode, seek, and ring reset.
 */

#include "datamosh.h"
#include <assert.h>
#include <stdio.h>

i32 main() {
    MediaPool *pool = MediaPool(4u * 1024u * 1024u);
    assert(pool != nullptr);
    assert(MediaPool_capacityBytes(pool) >= 4u * 1024u * 1024u);

    MediaArena *arena = MediaArena(pool, 1024u * 1024u);
    assert(arena != nullptr);
    assert(MediaArena_capacityBytes(arena) == 1024u * 1024u);

    VideoDecoder *dec = VideoDecoder_synthetic(64u, 32u, 60u, 10u);
    assert(dec != nullptr);
    VideoStreamInfo info = VideoDecoder_streamInfo(dec);
    assert(info.width == 64u && info.height == 32u && info.fpsNum == 60u);

    MediaFrame f0;
    assert(VideoDecoder_readFrame(dec, arena, &f0));
    assert(MediaFrame_isValid(&f0));
    assert(MediaPool_contains(pool, f0.data));
    assert(f0.frameIndex == 0u && f0.ptsUs == 0u);
    assert(f0.data[3] == 255u);

    MediaFrame f1;
    assert(VideoDecoder_readFrame(dec, arena, &f1));
    assert(MediaFrame_isValid(&f1));
    assert(f1.frameIndex == 1u && f1.ptsUs > 0u);
    assert(f1.data != f0.data);

    MediaArena_reset(arena);
    assert(MediaArena_usedBytes(arena) == 0u);

    assert(VideoDecoder_seekUs(dec, 50000u));
    MediaFrame fSeek;
    assert(VideoDecoder_readFrame(dec, arena, &fSeek));
    assert(MediaFrame_isValid(&fSeek));
    assert(fSeek.frameIndex == 3u);
    assert(fSeek.data == f0.data);

    VideoDecoder_destroy(dec);
    MediaArena_destroy(arena);
    MediaPool_destroy(pool);

    VideoDecoder *missingNull = VideoDecoder_avf(nullptr);
    assert(missingNull == nullptr);
    VideoDecoder *missingFile = VideoDecoder_avf("/nonexistent/datamosh/missing_clip.mp4");
    assert(missingFile == nullptr);

    Datamosh_shutdown();
    puts("datamosh_test: PASS");
    return 0;
}
