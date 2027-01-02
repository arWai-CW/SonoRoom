/* Copyright (c) 2010-Now Christof Ressi, Winfried Ritsch and others. 
 * For information on usage and redistribution, and for a DISCLAIMER OF ALL
 * WARRANTIES, see the file, "LICENSE.txt," in this distribution.  */

#include "aoo/aoo_opus.h"
#include "aoo/aoo_utils.hpp"
#include "common.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <memory>
#include <vector>

namespace {

void print_settings(const aoo_format_opus& f){
    const char *type;
    switch (f.signal_type){
    case OPUS_SIGNAL_MUSIC:
        type = "music";
        break;
    case OPUS_SIGNAL_VOICE:
        type = "voice";
        break;
    default:
        type = "auto";
        break;
    }

    const char *apptype;
    switch (f.application_type){
    case OPUS_APPLICATION_RESTRICTED_LOWDELAY:
        apptype = "lowdelay";
        break;
    case OPUS_APPLICATION_VOIP:
        apptype = "voice";
        break;
    case OPUS_APPLICATION_AUDIO:
    default:
        apptype = "audio";
        break;
    }

    
    LOG_VERBOSE("Opus settings: "
                << "nchannels = " << f.header.nchannels
                << ", blocksize = " << f.header.blocksize
                << ", samplerate = " << f.header.samplerate
                << ", bitrate = " << f.bitrate
                << ", complexity = " << f.complexity
                << ", application = " << apptype
                << ", signal type = " << type);
    if (f.dred_duration > 0 || f.packet_loss_perc > 0 || f.inband_fec || f.decoder_complexity > 0){
        LOG_VERBOSE("Opus recovery settings: "
                    << "dred_duration = " << f.dred_duration
                    << ", packet_loss_perc = " << f.packet_loss_perc
                    << ", inband_fec = " << f.inband_fec
                    << ", decoder_complexity = " << f.decoder_complexity);
    }
}

/*/////////////////////// codec base ////////////////////////*/

struct codec {
    codec(){
        memset(&format, 0, sizeof(format));
    }
    aoo_format_opus format;
};

void validate_recovery_settings(aoo_format_opus& f)
{
    f.dred_duration = std::clamp<int32_t>(f.dred_duration, 0, 104);
    f.packet_loss_perc = std::clamp<int32_t>(f.packet_loss_perc, 0, 100);
    f.inband_fec = std::clamp<int32_t>(f.inband_fec, 0, 1);
    f.decoder_complexity = std::clamp<int32_t>(f.decoder_complexity, 0, 10);
}

void validate_format(aoo_format_opus& f)
{
    // validate samplerate
    switch (f.header.samplerate){
    case 8000:
    case 12000:
    case 16000:
    case 24000:
    case 48000:
        break;
    default:
        LOG_VERBOSE("Opus: samplerate " << f.header.samplerate
                    << " not supported - using 48000");
        f.header.samplerate = 48000;
        break;
    }
    // validate channels (LATER support multichannel!)
    if (f.header.nchannels < 1 || f.header.nchannels > 255){
        LOG_WARNING("Opus: channel count " << f.header.nchannels <<
                    " out of range - using 1 channels");
        f.header.nchannels = 1;
    }
    // validate blocksize
    int minblocksize = f.header.samplerate / 400; // 120 samples @ 48 kHz
    int maxblocksize = minblocksize * 24; // 2880 samples @ 48 kHz
    int blocksize = f.header.blocksize;
    if (blocksize < minblocksize){
        f.header.blocksize = minblocksize;
    } else if (blocksize > maxblocksize){
        f.header.blocksize = maxblocksize;
    } else {
        // round down
        while (blocksize > (minblocksize * 2)-1){
            minblocksize *= 2;
        }
        f.header.blocksize = minblocksize;
    }
    // validate application type, default to AUDIO
    if (f.application_type == 0) {
        f.application_type = OPUS_APPLICATION_AUDIO;
    }
    // bitrate, complexity and signal type should be validated by opus
    // validate speech recovery settings (Opus 1.5+ DRED / Deep PLC)
    validate_recovery_settings(f);
}

int32_t codec_getformat(void *x, aoo_format_storage *f)
{
    auto c = static_cast<codec *>(x);
    if (c->format.header.codec){
        memcpy(f, &c->format, sizeof(aoo_format_opus));
        return sizeof(aoo_format_opus);
    } else {
        return 0;
    }
}

/*/////////////////////////// encoder //////////////////////*/

struct encoder : codec {
    ~encoder(){
        if (state){
            opus_multistream_encoder_destroy(state);
        }
    }
    OpusMSEncoder *state = nullptr;
};

void *encoder_new(){
    return new encoder;
}

void encoder_free(void *enc){
    delete (encoder *)enc;
}

int32_t encoder_encode(void *enc,
                       const aoo_sample *s, int32_t n,
                       char *buf, int32_t size)
{
    auto c = static_cast<encoder *>(enc);
    if (c->state){
        auto framesize = n / c->format.header.nchannels;
        auto result = opus_multistream_encode_float(
                    c->state, s, framesize, (unsigned char *)buf, size);
        if (result > 0){
            return result;
        } else {
            LOG_VERBOSE("Opus: opus_encode_float() failed with error code " << result);
        }
    }
    return 0;
}

int32_t encoder_setformat(void *enc, aoo_format *f){
    if (strcmp(f->codec, AOO_CODEC_OPUS)){
        return 0;
    }
    auto c = static_cast<encoder *>(enc);
    auto fmt = reinterpret_cast<aoo_format_opus *>(f);

    validate_format(*fmt);

    int error = 0;
    if (c->state){
        opus_multistream_encoder_destroy(c->state);
    }
    // setup channel mapping
    auto nchannels = fmt->header.nchannels;
    unsigned char mapping[256];
    for (int i = 0; i < nchannels; ++i){
        mapping[i] = i;
    }
    memset(mapping + nchannels, 255, 256 - nchannels);
    // Keep decoupled streams across all channel counts (including stereo) so
    // wire compatibility with upstream SonoBus peers is preserved.
    int streams = nchannels;
    int coupled_streams = 0;
    // create state
    c->state = opus_multistream_encoder_create(fmt->header.samplerate,
                                       nchannels, streams, coupled_streams, mapping,
                                       fmt->application_type, &error);
    if (error == OPUS_OK){
        assert(c->state != nullptr);
        // apply settings
        // complexity
        opus_multistream_encoder_ctl(c->state, OPUS_SET_COMPLEXITY(fmt->complexity));
        opus_multistream_encoder_ctl(c->state, OPUS_GET_COMPLEXITY(&fmt->complexity));
        // bitrate
        opus_multistream_encoder_ctl(c->state, OPUS_SET_BITRATE(fmt->bitrate));
    #if 0
        // This control is broken in opus_multistream_encoder (as of opus v1.3.2)
        // because it would always return the default bitrate.
        // The only thing we can do is omit the function and just keep the input value.
        // This means that clients have to explicitly check for OPUS_AUTO and
        // OPUS_BITRATE_MAX when reading the 'bitrate' value after encoder_setformat().
        opus_multistream_encoder_ctl(c->state, OPUS_GET_BITRATE(&fmt->bitrate));
    #endif
        // signal type
        opus_multistream_encoder_ctl(c->state, OPUS_SET_SIGNAL(fmt->signal_type));
        opus_multistream_encoder_ctl(c->state, OPUS_GET_SIGNAL(&fmt->signal_type));
        // SonoRoom: disable DTX to avoid silence-suppression dropouts on
        // quiet musical passages.
        opus_multistream_encoder_ctl(c->state, OPUS_SET_DTX(0));
#ifdef OPUS_SET_DRED_DURATION
        // SonoRoom Chat mode: Deep REDundancy (DRED), packet loss hint and
        // in-band FEC. All fields are zero on the music/low-latency path.
        if (fmt->dred_duration > 0 || fmt->packet_loss_perc > 0 || fmt->inband_fec > 0){
            opus_multistream_encoder_ctl(c->state,
                OPUS_SET_PACKET_LOSS_PERC(fmt->packet_loss_perc));
            opus_multistream_encoder_ctl(c->state,
                OPUS_SET_INBAND_FEC(fmt->inband_fec ? 1 : 0));
            if (fmt->dred_duration > 0){
                // Multistream ctl does not forward DRED; configure each stream encoder.
                for (int s = 0; s < streams; ++s){
                    OpusEncoder *stream_enc = nullptr;
                    if (opus_multistream_encoder_ctl(c->state,
                            OPUS_MULTISTREAM_GET_ENCODER_STATE(s, &stream_enc)) == OPUS_OK
                        && stream_enc){
                        if (opus_encoder_ctl(stream_enc,
                                OPUS_SET_DRED_DURATION(fmt->dred_duration)) != OPUS_OK){
                            LOG_WARNING("Opus: failed to enable DRED on stream " << s);
                        }
                    }
                }
            }
        }
#else
        // Older system libopus (pre-1.5): DRED/Deep PLC unavailable.
        fmt->dred_duration = 0;
        fmt->packet_loss_perc = 0;
        fmt->inband_fec = 0;
        fmt->decoder_complexity = 0;
#endif
    } else {
        LOG_ERROR("Opus: opus_encoder_create() failed with error code " << error);
        return 0;
    }

    // save and print settings
    memcpy(&c->format, fmt, sizeof(aoo_format_opus));
    c->format.header.codec = AOO_CODEC_OPUS; // !
    print_settings(c->format);

    return 1;
}

#define encoder_getformat codec_getformat

int32_t encoder_writeformat(void *enc, aoo_format *fmt,
                            char *buf, int32_t size){
    if (size >= 16){
        // if encoder is null we assume the format passed in
        // is actually a reference to an aoo_format_opus,
        // and this call is used for serialization purposes
        aoo_format_opus * ofmt;
        if (enc == nullptr) {
            ofmt = reinterpret_cast<aoo_format_opus *>(fmt);            
        }
        else {
            auto c = static_cast<encoder *>(enc);
            ofmt = &c->format;
            memcpy(fmt, &ofmt->header, sizeof(aoo_format));
        }
        aoo::to_bytes<int32_t>(ofmt->bitrate, buf);
        aoo::to_bytes<int32_t>(ofmt->complexity, buf + 4);
        aoo::to_bytes<int32_t>(ofmt->signal_type, buf + 8);
        aoo::to_bytes<int32_t>(ofmt->application_type, buf + 12);
        int32_t written = 16;
        if (size >= 32){
            aoo::to_bytes<int32_t>(ofmt->dred_duration, buf + 16);
            aoo::to_bytes<int32_t>(ofmt->packet_loss_perc, buf + 20);
            aoo::to_bytes<int32_t>(ofmt->inband_fec, buf + 24);
            aoo::to_bytes<int32_t>(ofmt->decoder_complexity, buf + 28);
            written = 32;
        }
        return written;
    } else {
        LOG_WARNING("Opus: couldn't write settings");
        return -1;
    }
}

int32_t encoder_readformat(void *enc, aoo_format *fmt,
                           const char *buf, int32_t size){
    if (strcmp(fmt->codec, AOO_CODEC_OPUS)){
        LOG_ERROR("opus: wrong format!");
        return -1;
    }
    if (size >= 12){
        auto c = static_cast<encoder *>(enc);
        aoo_format_opus f;
        int32_t retsize = 12;
        // opus will validate for us
        memcpy(&f.header, fmt, sizeof(aoo_format));
        f.bitrate = aoo::from_bytes<int32_t>(buf);
        f.complexity = aoo::from_bytes<int32_t>(buf + 4);
        f.signal_type = aoo::from_bytes<int32_t>(buf + 8);
        if (size >= 16) {
            f.application_type = aoo::from_bytes<int32_t>(buf + 12);
            retsize = 16;
        } else {
            f.application_type = OPUS_APPLICATION_AUDIO;
        }
        f.dred_duration = 0;
        f.packet_loss_perc = 0;
        f.inband_fec = 0;
        f.decoder_complexity = 0;
        if (size >= 32) {
            f.dred_duration = aoo::from_bytes<int32_t>(buf + 16);
            f.packet_loss_perc = aoo::from_bytes<int32_t>(buf + 20);
            f.inband_fec = aoo::from_bytes<int32_t>(buf + 24);
            f.decoder_complexity = aoo::from_bytes<int32_t>(buf + 28);
            retsize = 32;
        }
        
        if (encoder_setformat(c, reinterpret_cast<aoo_format *>(&f))){
            // it could have been modified during validation, need to re-write the base format of 
            // passed in value
            memcpy(fmt, &f.header, sizeof(aoo_format));
            
            return retsize; // number of bytes
        } else {
            return -1; // error
        }
    } else {
        LOG_ERROR("Opus: couldn't read format - too little data!");
        return -1;
    }
}

int32_t encoder_reset(void *enc) {
    auto c = static_cast<encoder *>(enc);
    if (c->state){
        opus_multistream_encoder_ctl(c->state, OPUS_RESET_STATE);
        return 1;
    }
    return 0;
}


/*/////////////////////// decoder ///////////////////////////*/

#ifdef OPUS_SET_DRED_DURATION
// Parse one subpacket from a multistream packet and, for self-delimited
// streams, produce an equivalent plain Opus packet in `plain` by removing
// the extra self-delimited frame size field. Returns the subpacket size in
// the multistream packet, or a negative Opus error code.
static int32_t parse_opus_subpacket(const unsigned char *data, int32_t len,
                                    bool self_delimited,
                                    std::vector<unsigned char> &plain)
{
    if (len < 1) return OPUS_INVALID_PACKET;
    const unsigned char *d = data;
    int32_t l = len;
    unsigned char toc = *d++; l--;
    int code = toc & 3;
    int count = 0;
    bool cbr = false;
    int32_t pad = 0;
    int32_t sizes[48] = {};

    auto read_size = [](const unsigned char *p, int32_t avail,
                        int32_t &size, int32_t &bytes) -> bool {
        if (avail < 1) return false;
        if (p[0] < 252){
            size = p[0];
            bytes = 1;
        } else if (avail >= 2){
            size = 4 * p[1] + p[0];
            bytes = 2;
        } else {
            return false;
        }
        return true;
    };

    if (code == 0){
        count = 1;
    } else if (code == 1){
        count = 2;
        cbr = true;
    } else if (code == 2){
        count = 2;
        int32_t sz = 0, b = 0;
        if (!read_size(d, l, sz, b) || sz > l - b) return OPUS_INVALID_PACKET;
        d += b; l -= b;
        sizes[0] = sz;
    } else {
        if (l < 1) return OPUS_INVALID_PACKET;
        unsigned char ch = *d++; l--;
        count = ch & 0x3F;
        if (count <= 0 || count > 48) return OPUS_INVALID_PACKET;
        if (ch & 0x40){
            int32_t p = 0;
            do {
                if (l <= 0) return OPUS_INVALID_PACKET;
                p = *d++; l--;
                int32_t tmp = p == 255 ? 254 : p;
                l -= tmp;
                pad += tmp;
            } while (p == 255);
            if (l < 0) return OPUS_INVALID_PACKET;
        }
        cbr = !(ch & 0x80);
        if (!cbr){
            for (int i = 0; i < count - 1; ++i){
                int32_t sz = 0, b = 0;
                if (!read_size(d, l, sz, b) || sz > l - b) return OPUS_INVALID_PACKET;
                d += b; l -= b;
                sizes[i] = sz;
            }
        }
    }

    int32_t pre_sd = int32_t(d - data);
    int32_t sd_len = 0;
    if (self_delimited){
        int32_t sz = 0, b = 0;
        if (!read_size(d, l, sz, b) || sz > l - b) return OPUS_INVALID_PACKET;
        d += b; l -= b;
        sizes[count - 1] = sz;
        sd_len = b;
        if (cbr){
            for (int i = 0; i < count - 1; ++i) sizes[i] = sz;
        }
    } else {
        if (code == 0){
            sizes[0] = l;
        } else if (code == 1){
            if (l & 1) return OPUS_INVALID_PACKET;
            sizes[0] = sizes[1] = l / 2;
        } else if (cbr){
            if (l % count != 0) return OPUS_INVALID_PACKET;
            for (int i = 0; i < count; ++i) sizes[i] = l / count;
        } else {
            int32_t remaining = l;
            for (int i = 0; i < count - 1; ++i) remaining -= sizes[i];
            if (remaining < 0) return OPUS_INVALID_PACKET;
            sizes[count - 1] = remaining;
        }
    }

    int32_t total = 0;
    for (int i = 0; i < count; ++i) total += sizes[i];
    if (total > l) return OPUS_INVALID_PACKET;
    int32_t packet_offset = int32_t(d - data) + total + pad;
    if (packet_offset > len) return OPUS_INVALID_PACKET;

    if (self_delimited){
        plain.clear();
        const size_t needed = size_t(packet_offset - sd_len);
        if (plain.capacity() < needed){
            plain.reserve(needed);
        }
        plain.insert(plain.end(), data, data + pre_sd);
        plain.insert(plain.end(), data + pre_sd + sd_len, data + packet_offset);
    }
    return packet_offset;
}
#endif

struct decoder : codec {
    ~decoder(){
#ifdef OPUS_SET_DRED_DURATION
        if (dred){
            opus_dred_free(dred);
        }
        if (dred_decoder){
            opus_dred_decoder_destroy(dred_decoder);
        }
#endif
        if (state){
            opus_multistream_decoder_destroy(state);
        }
    }
    OpusMSDecoder * state = nullptr;
    int32_t state_size = 0;
#ifdef OPUS_SET_DRED_DURATION
    OpusDREDDecoder *dred_decoder = nullptr;
    OpusDRED *dred = nullptr;
    std::vector<unsigned char> dred_scratch;
    std::vector<float> dred_tmp;
#endif
};

void *decoder_new(){
    return new decoder;
}

void decoder_free(void *dec){
    delete (decoder *)dec;
}

int32_t decoder_decode(void *dec,
                       const char *buf, int32_t size,
                       aoo_sample *s, int32_t n)
{
    auto c = static_cast<decoder *>(dec);
    if (c->state){
        auto framesize = n / c->format.header.nchannels;
        auto result = opus_multistream_decode_float(
                    c->state, (const unsigned char *)buf, size, s, framesize, 0);
        if (result > 0){
            return result;
        } else if (result < 0) {
            LOG_VERBOSE("Opus: opus_decode_float() failed with error code " << result);
            return result;
        }
    }
    return 0;
}

bool decoder_dosetformat(decoder *c, aoo_format_opus& f){
    // Validate the remote format before destroying any existing decoder state:
    // a malformed format message must not disrupt an active stream.
    const int32_t samplerate = f.header.samplerate;
    switch (samplerate){
    case 8000:
    case 12000:
    case 16000:
    case 24000:
    case 48000:
        break;
    default:
        LOG_WARNING("Opus: samplerate " << samplerate << " not supported");
        return false;
    }
    const int32_t nchannels = f.header.nchannels;
    if (nchannels < 1 || nchannels > 255){
        LOG_WARNING("Opus: channel count " << nchannels << " out of range");
        return false;
    }
    // Opus frames are at most 120 ms long (5760 samples at 48 kHz).
    const int64_t max_blocksize = (static_cast<int64_t>(samplerate) * 120) / 1000;
    if (f.header.blocksize <= 0 || static_cast<int64_t>(f.header.blocksize) > max_blocksize){
        LOG_WARNING("Opus: blocksize " << f.header.blocksize << " out of range (max "
                    << max_blocksize << " at " << samplerate << " Hz)");
        return false;
    }
    if (c->state){
        opus_multistream_decoder_destroy(c->state);
        c->state = nullptr;
    }
#ifdef OPUS_SET_DRED_DURATION
    if (c->dred){
        opus_dred_free(c->dred);
        c->dred = nullptr;
    }
    if (c->dred_decoder){
        opus_dred_decoder_destroy(c->dred_decoder);
        c->dred_decoder = nullptr;
    }
#endif
    int error = 0;
    // setup channel mapping (nchannels was validated above)
    unsigned char mapping[256];
    for (int i = 0; i < nchannels; ++i){
        mapping[i] = i;
    }
    memset(mapping + nchannels, 255, 256 - nchannels);
    // Keep decoupled streams across all channel counts (including stereo) so
    // wire compatibility with upstream SonoBus peers is preserved.
    int streams = nchannels;
    int coupled_streams = 0;
    // create state
    c->state = opus_multistream_decoder_create(f.header.samplerate,
                                       nchannels, streams, coupled_streams, mapping,
                                       &error);
    if (error == OPUS_OK){
        assert(c->state != nullptr);
        c->state_size = opus_multistream_decoder_get_size(streams, coupled_streams);
#ifdef OPUS_SET_DRED_DURATION
        // Chat mode: decoder complexity >= 5 enables Opus Deep PLC.
        if (f.decoder_complexity > 0){
            opus_multistream_decoder_ctl(c->state, OPUS_SET_COMPLEXITY(f.decoder_complexity));
            opus_multistream_decoder_ctl(c->state, OPUS_GET_COMPLEXITY(&f.decoder_complexity));
        }
        // Chat mode: prepare DRED decoder state for loss recovery.
        c->dred_scratch.clear();
        c->dred_tmp.clear();
        if (f.dred_duration > 0){
            int dred_error = OPUS_OK;
            c->dred_decoder = opus_dred_decoder_create(&dred_error);
            if (!c->dred_decoder || dred_error != OPUS_OK){
                LOG_WARNING("Opus: failed to create DRED decoder (" << dred_error << ")");
                c->dred_decoder = nullptr;
            } else {
                dred_error = OPUS_OK;
                c->dred = opus_dred_alloc(&dred_error);
                if (!c->dred || dred_error != OPUS_OK){
                    LOG_WARNING("Opus: failed to allocate DRED state (" << dred_error << ")");
                    if (c->dred){
                        opus_dred_free(c->dred);
                        c->dred = nullptr;
                    }
                    opus_dred_decoder_destroy(c->dred_decoder);
                    c->dred_decoder = nullptr;
                } else {
                    // Preallocate loss-recovery scratch buffers so the packet
                    // loss path does not allocate on the audio thread.
                    c->dred_scratch.reserve(4096);
                    const int32_t max_frames = std::max<int32_t>(
                        f.header.blocksize, (f.header.samplerate * 120) / 1000);
                    c->dred_tmp.assign(size_t(std::max<int32_t>(max_frames, 960)), 0.0f);
                }
            }
        }
#else
        // Older system libopus (pre-1.5): Deep PLC unavailable.
        f.decoder_complexity = 0;
#endif
        // these are actually encoder settings and do anything on the decoder
    #if 0
        // complexity
        opus_multistream_decoder_ctl(c->state, OPUS_SET_COMPLEXITY(f.complexity));
        opus_multistream_decoder_ctl(c->state, OPUS_GET_COMPLEXITY(&f.complexity));
        // bitrate
        opus_multistream_decoder_ctl(c->state, OPUS_SET_BITRATE(f.bitrate));
        opus_multistream_decoder_ctl(c->state, OPUS_GET_BITRATE(&f.bitrate));
        // signal type
        opus_multistream_decoder_ctl(c->state, OPUS_SET_SIGNAL(f.signal_type));
        opus_multistream_decoder_ctl(c->state, OPUS_GET_SIGNAL(&f.signal_type));
    #endif
        // save and print settings
        memcpy(&c->format, &f, sizeof(aoo_format_opus));
        c->format.header.codec = AOO_CODEC_OPUS; // !
        print_settings(f);
        return true;
    } else {
        LOG_ERROR("Opus: opus_decoder_create() failed with error code " << error);
        return false;
    }
}

int32_t decoder_setformat(void *dec, aoo_format *f)
{
    if (strcmp(f->codec, AOO_CODEC_OPUS)){
        return 0;
    }

    auto c = static_cast<decoder *>(dec);
    auto fmt = reinterpret_cast<aoo_format_opus *>(f);

    validate_format(*fmt);

    return decoder_dosetformat(c, *fmt);
}

#define decoder_getformat codec_getformat

int32_t decoder_readformat(void *dec, aoo_format *fmt,
                           const char *buf, int32_t size){
    if (strcmp(fmt->codec, AOO_CODEC_OPUS)){
        LOG_ERROR("opus: wrong format!");
        return -1;
    }
    if (size >= 12){
        auto c = static_cast<decoder *>(dec);
        aoo_format_opus f;
        int32_t retsize = 12;
        // opus will validate for us
        memcpy(&f.header, fmt, sizeof(aoo_format));
        f.bitrate = aoo::from_bytes<int32_t>(buf);
        f.complexity = aoo::from_bytes<int32_t>(buf + 4);
        f.signal_type = aoo::from_bytes<int32_t>(buf + 8);
        if (size >= 16) {
            f.application_type = aoo::from_bytes<int32_t>(buf + 12);
            retsize = 16;
        } else {
            f.application_type = OPUS_APPLICATION_AUDIO;
        }
        f.dred_duration = 0;
        f.packet_loss_perc = 0;
        f.inband_fec = 0;
        f.decoder_complexity = 0;
        if (size >= 32) {
            f.dred_duration = aoo::from_bytes<int32_t>(buf + 16);
            f.packet_loss_perc = aoo::from_bytes<int32_t>(buf + 20);
            f.inband_fec = aoo::from_bytes<int32_t>(buf + 24);
            f.decoder_complexity = aoo::from_bytes<int32_t>(buf + 28);
            retsize = 32;
        }
        
        validate_recovery_settings(f);
        if (decoder_dosetformat(c, f)){
            return retsize; // number of bytes
        } else {
            return -1; // error
        }
    } else {
        LOG_ERROR("Opus: couldn't read format - too little data!");
        return -1;
    }
}

int32_t decoder_reset(void *enc) {
    auto c = static_cast<decoder *>(enc);
    if (c->state){
        opus_multistream_decoder_ctl(c->state, OPUS_RESET_STATE);
        return 1;
    }
    return 0;
}


aoo_codec codec_class = {
    AOO_CODEC_OPUS,
    encoder_new,
    encoder_free,
    encoder_setformat,
    encoder_getformat,
    encoder_readformat,
    encoder_writeformat,
    encoder_encode,
    encoder_reset,
    decoder_new,
    decoder_free,
    decoder_setformat,
    decoder_getformat,
    decoder_readformat,
    decoder_decode,
    decoder_reset
};

} // namespace

void aoo_codec_opus_setup(aoo_codec_registerfn fn){
    fn(AOO_CODEC_OPUS, &codec_class);
}

bool aoo::decoder::has_opus_dred() const {
#ifdef OPUS_SET_DRED_DURATION
    if (codec_ != &codec_class || !obj_){
        return false;
    }
    auto c = static_cast<::decoder*>(obj_);
    return c->state && c->dred_decoder && c->dred &&
           c->format.dred_duration > 0;
#else
    return false;
#endif
}

bool aoo::decoder::copy_opus_state_to(aoo::decoder& target) const {
    if (codec_ != &codec_class || target.codec_ != codec_ ||
        target.nchannels() != nchannels() || target.samplerate() != samplerate()){
        return false;
    }
    auto source = static_cast<::decoder*>(obj_);
    auto destination = static_cast<::decoder*>(target.obj_);
    if (!source->state || !destination->state ||
        source->state_size != destination->state_size){
        return false;
    }
    // Opus multistream decoder state is contiguous and can be copied.
    std::memcpy(destination->state, source->state, source->state_size);
    return true;
}

int32_t aoo::decoder::decode_opus_dred(const char *buf, int32_t size,
                                       int32_t blocks_back,
                                       aoo_sample *out, int32_t n) {
#ifdef OPUS_SET_DRED_DURATION
    if (codec_ != &codec_class || !buf || size <= 0 || blocks_back <= 0 ||
        !out || n <= 0){
        return -1;
    }
    auto c = static_cast<::decoder*>(obj_);
    if (!c->state || !c->dred_decoder || !c->dred ||
        c->format.dred_duration <= 0){
        return -1;
    }
    const int32_t nchannels = c->format.header.nchannels;
    const int32_t samplerate = c->format.header.samplerate;
    if (nchannels <= 0 || nchannels > 255 || samplerate <= 0 ||
        (n % nchannels) != 0){
        return -1;
    }
    const int32_t framesize = n / nchannels;
    if (framesize <= 0 || size_t(framesize) > c->dred_tmp.size()){
        return -1;
    }
    const int32_t blocks_samples = blocks_back * framesize;
    if (blocks_samples > samplerate){
        // DRED history is at most one second.
        return -1;
    }
    const int32_t max_dred_samples = std::min(samplerate, blocks_samples);
    const int32_t dred_offset = blocks_samples;
    const unsigned char *data = reinterpret_cast<const unsigned char *>(buf);
    int32_t pos = 0;
    float *tmp = c->dred_tmp.data();
    for (int32_t stream = 0; stream < nchannels; ++stream){
        if (pos >= size) return -1;
        const unsigned char *dred_data = nullptr;
        int32_t dred_len = 0;
        int32_t sub_len = 0;
        if (stream < nchannels - 1){
            int32_t consumed = parse_opus_subpacket(data + pos, size - pos, true,
                                                    c->dred_scratch);
            if (consumed <= 0 || c->dred_scratch.empty()) return -1;
            sub_len = consumed;
            dred_data = c->dred_scratch.data();
            dred_len = int32_t(c->dred_scratch.size());
        } else {
            sub_len = size - pos;
            dred_data = data + pos;
            dred_len = sub_len;
        }
        if (sub_len <= 0 || pos + sub_len > size) return -1;
        pos += sub_len;
        int32_t dred_end = 0;
        int32_t parsed = opus_dred_parse(c->dred_decoder, c->dred, dred_data,
                                         dred_len, max_dred_samples,
                                         samplerate, &dred_end, 0);
        if (parsed <= 0) return -1;
        OpusDecoder *stream_dec = nullptr;
        if (opus_multistream_decoder_ctl(c->state,
                OPUS_MULTISTREAM_GET_DECODER_STATE(stream, &stream_dec)) != OPUS_OK
            || !stream_dec){
            return -1;
        }
        int32_t ret = opus_decoder_dred_decode_float(stream_dec, c->dred,
                                                     dred_offset, tmp,
                                                     framesize);
        if (ret != framesize) return -1;
        for (int32_t i = 0; i < framesize; ++i){
            out[i * nchannels + stream] = tmp[i];
        }
    }
    if (pos != size) return -1;
    return framesize;
#else
    (void)buf; (void)size; (void)blocks_back; (void)out; (void)n;
    return -1;
#endif
}
