// Verify the upgraded Opus codec and Chat-mode DRED/Deep PLC wiring.
#include "aoo/aoo_utils.hpp"
#include "common.hpp"
#include "aoo/aoo_opus.h"
#include "aoo/aoo_pcm.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace aoo;

static int failures = 0;

static void check(bool ok, const char *msg){
    if (!ok){
        std::printf("FAIL: %s\n", msg);
        ++failures;
    }
}

static aoo_format_opus make_format(int nchannels, int samplerate, int blocksize){
    aoo_format_opus fmt;
    std::memset(&fmt, 0, sizeof(fmt));
    fmt.header.codec = AOO_CODEC_OPUS;
    fmt.header.nchannels = nchannels;
    fmt.header.samplerate = samplerate;
    fmt.header.blocksize = blocksize;
    fmt.bitrate = 128000;
    fmt.complexity = 10;
    fmt.signal_type = OPUS_SIGNAL_VOICE;
    fmt.application_type = OPUS_APPLICATION_AUDIO;
    return fmt;
}

static std::vector<float> make_pcm(int block, int frame, int nchannels){
    const int samplerate = 48000;
    std::vector<float> pcm(frame * nchannels);
    for (int i = 0; i < frame; ++i){
        const float t = (block * frame + i) / float(samplerate);
        pcm[i * nchannels] = 0.3f * std::sin(2.0f * 3.14159265f * 220.0f * t);
        if (nchannels > 1){
            pcm[i * nchannels + 1] = 0.3f * std::sin(2.0f * 3.14159265f * 330.0f * t);
        }
    }
    return pcm;
}

int main(){
    // Verify the linked Opus version is 1.5+ (DRED/Deep PLC capable).
    const char *version = opus_get_version_string();
    std::printf("Opus version: %s\n", version);
    int major = 0, minor = 0;
    check(version && std::sscanf(version, "libopus %d.%d", &major, &minor) == 2,
          "opus_get_version_string() has expected format");
    check(major > 1 || (major == 1 && minor >= 5),
          "Opus version is 1.5 or newer");

    aoo_codec_pcm_setup(aoo_register_codec);
    aoo_codec_opus_setup(aoo_register_codec);
    auto codec = find_codec(AOO_CODEC_OPUS);
    check(codec != nullptr, "Opus codec is registered");
    if (!codec) return 1;

    const int nchannels = 2;
    const int samplerate = 48000;
    const int frame = 960;

    // Music / low-latency profile: recovery fields stay zero.
    auto music = make_format(nchannels, samplerate, frame);
    check(music.dred_duration == 0 && music.packet_loss_perc == 0 &&
          music.inband_fec == 0 && music.decoder_complexity == 0,
          "music format keeps DRED/Deep PLC disabled");
    char music_settings[256] = {};
    int music_len = codec->serialize_format(
        reinterpret_cast<aoo_format&>(music), music_settings, sizeof(music_settings));
    check(music_len == 32, "music format serializes to 32 bytes");
    check(aoo::from_bytes<int32_t>(music_settings + 16) == 0,
          "music serialized DRED duration is zero");

    // Chat profile: DRED, loss hint, FEC and decoder Deep PLC complexity.
    auto chat = make_format(nchannels, samplerate, frame);
    chat.dred_duration = 100;
    chat.packet_loss_perc = 10;
    chat.inband_fec = 1;
    chat.decoder_complexity = 10;
    char chat_settings[256] = {};
    int chat_len = codec->serialize_format(
        reinterpret_cast<aoo_format&>(chat), chat_settings, sizeof(chat_settings));
    check(chat_len == 32, "chat format serializes to 32 bytes");
    check(aoo::from_bytes<int32_t>(chat_settings + 16) == 100,
          "chat serialized DRED duration is 100");
    check(aoo::from_bytes<int32_t>(chat_settings + 20) == 10,
          "chat serialized packet loss percentage is 10");
    check(aoo::from_bytes<int32_t>(chat_settings + 24) == 1,
          "chat serialized in-band FEC flag is 1");
    check(aoo::from_bytes<int32_t>(chat_settings + 28) == 10,
          "chat serialized decoder complexity is 10");

    // Encode Chat packets and decode a lost packet from a future packet's DRED.
    auto encoder = codec->create_encoder();
    check(encoder && encoder->set_format(reinterpret_cast<aoo_format&>(chat)),
          "chat encoder accepts format");
    if (!encoder) return 1;
    std::vector<std::vector<char>> packets(6);
    for (int k = 0; k < 6; ++k){
        auto pcm = make_pcm(k, frame, nchannels);
        char buf[4000];
        int n = encoder->encode(pcm.data(), frame * nchannels, buf, sizeof(buf));
        check(n > 0, "chat encode succeeds");
        if (n <= 0) return 1;
        packets[k].assign(buf, buf + n);
    }

    auto decoder = codec->create_decoder();
    aoo_format dfmt;
    std::memset(&dfmt, 0, sizeof(dfmt));
    dfmt.codec = AOO_CODEC_OPUS;
    dfmt.nchannels = nchannels;
    dfmt.samplerate = samplerate;
    dfmt.blocksize = frame;
    int read_len = decoder ? decoder->read_format(dfmt, chat_settings, chat_len) : -1;
    check(read_len == 32, "decoder reads 32-byte chat format");
    if (!decoder) return 1;

    std::vector<float> out(frame * nchannels);
    check(decoder->decode(packets[0].data(), packets[0].size(),
                          out.data(), frame * nchannels) == frame,
          "decode packet 0");
    // Packet 1 is lost; packet 2 carries its DRED history (one block back).
    int dred_ret = decoder->decode_opus_dred(packets[2].data(), packets[2].size(),
                                             1, out.data(), frame * nchannels);
    double energy = 0.0;
    for (float v : out) energy += double(v) * double(v);
    check(dred_ret == frame, "DRED recovers a lost stereo block");
    check(energy > 0.0, "DRED recovery produces non-silent audio");
    // Two-block gap: packet 4 carries DRED for packet 2.
    check(decoder->decode_opus_dred(packets[4].data(), packets[4].size(),
                                    2, out.data(), frame * nchannels) == frame,
          "DRED recovers a two-block gap");
    check(decoder->decode(packets[2].data(), packets[2].size(),
                          out.data(), frame * nchannels) == frame,
          "normal decode still works after DRED recovery");

    // Music format has no DRED data to parse.
    auto music_encoder = codec->create_encoder();
    check(music_encoder && music_encoder->set_format(reinterpret_cast<aoo_format&>(music)),
          "music encoder accepts format");
    if (music_encoder){
        auto pcm = make_pcm(0, frame, nchannels);
        char buf[4000];
        int n = music_encoder->encode(pcm.data(), frame * nchannels, buf, sizeof(buf));
        check(n > 0, "music encode succeeds");
        int err = OPUS_OK;
        OpusDREDDecoder *dred_decoder = opus_dred_decoder_create(&err);
        OpusDRED *dred = opus_dred_alloc(&err);
        int dred_end = 0;
        int parsed = (dred_decoder && dred) ?
            opus_dred_parse(dred_decoder, dred, reinterpret_cast<unsigned char *>(buf),
                            n, frame, samplerate, &dred_end, 0) : -1;
        check(parsed == 0, "music packet carries no DRED extension");
        if (dred) opus_dred_free(dred);
        if (dred_decoder) opus_dred_decoder_destroy(dred_decoder);
    }

    if (failures == 0){
        std::printf("room_opus_dred tests passed\n");
        return 0;
    }
    std::printf("%d room_opus_dred test(s) failed\n", failures);
    return 1;
}
