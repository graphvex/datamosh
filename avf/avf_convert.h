#ifndef GRAPHVEX_DATAMOSH_AVF_CONVERT_H
#define GRAPHVEX_DATAMOSH_AVF_CONVERT_H

/**
 * avf/avf_convert.h -- macOS AVFoundation video and audio conversion backend
 * supporting passthrough remux and hardware-accelerated streaming transcode.
 */

#include "vex.h"
#include "convert/convert_caps.h"

bool AvfConvert_video(string srcPath, string dstPath,
                      const ConvertOptions *opts, bool passthrough,
                      ConvertProgressFn onProgress, any progressUd,
                      volatile bool *cancelFlag,
                      utf8 *errBuf, bytes errCap);

bool AvfConvert_audio(string srcPath, string dstPath,
                      const ConvertOptions *opts,
                      ConvertProgressFn onProgress, any progressUd,
                      volatile bool *cancelFlag,
                      utf8 *errBuf, bytes errCap);

#endif
