#ifndef DATAMOSH_AVF_DECODER_H
#define DATAMOSH_AVF_DECODER_H

/**
 * avf/avf_decoder.h -- Apple AVFoundation / CoreVideo hardware video decoder
 * constructor seam for datamosh. Zero Objective-C or vendor types appear here.
 */

#include "vex.h"
#include "decode/video_decoder.h"

/**
 * Opens a media file on disk using AVURLAsset / AVAssetReader configured for
 * 32BGRA output and swizzles decoded frames into RGBA8 inside MediaArena.
 * Returns nullptr cleanly on missing, unreadable, or non-video inputs.
 * @param path NUL-terminated filesystem path to a video file
 * @return owned VideoDecoder instance, or nullptr on failure
 */
VideoDecoder *VideoDecoder_avf(string path);

#endif
