/* Copyright (c) 2010-Now Christof Ressi, Winfried Ritsch and others. 
 * For information on usage and redistribution, and for a DISCLAIMER OF ALL
 * WARRANTIES, see the file, "LICENSE.txt," in this distribution.  */

#pragma once

#include "aoo.h"

#if __has_include(<opus/opus_multistream.h>)
#include <opus/opus_multistream.h>
#else
#include <opus_multistream.h>
#endif

#ifdef __cplusplus
extern "C"
{
#endif

/*/////////////////// Opus codec ////////////////////////*/

#define AOO_CODEC_OPUS "opus"

typedef struct aoo_format_opus
{
    aoo_format header;
    int32_t bitrate; // 0: default
    int32_t complexity; // 0: default
    int32_t signal_type;
    int32_t application_type;
    // Opus 1.5+ speech recovery (Chat mode only; 0 disables).
    int32_t dred_duration; // DRED history in 10 ms frames (0..104)
    int32_t packet_loss_perc; // expected packet loss percentage (0..100)
    int32_t inband_fec; // 0/1: enable LBRR in-band FEC
    int32_t decoder_complexity; // 0 = default; >= 5 enables Deep PLC
} aoo_format_opus;

AOO_API void aoo_codec_opus_setup(aoo_codec_registerfn fn);

#ifdef __cplusplus
} // extern "C"
#endif
