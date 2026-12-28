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
        for (int ch = 0; ch < nchannels; ++ch){
            const float freq = 220.0f + 110.0f * ch;
            pcm[i * nchannels + ch] =
                0.3f * std::sin(2.0f * 3.14159265f * freq * t + 0.25f * ch);
        }
    }
    return pcm;
}

static bool channel_has_energy(const std::vector<float>& out, int nchannels, int channel){
    const int frames = int(out.size()) / nchannels;
    double energy = 0.0;
    for (int i = 0; i < frames; ++i){
        const double v = out[size_t(i) * nchannels + channel];
        energy += v * v;
    }
    return energy > 0.0;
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
    check(decoder->has_opus_dred(), "chat decoder reports DRED support");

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

    // Malformed and truncated multistream packets must fail cleanly.
    const auto expect_reject = [&](const std::vector<unsigned char>& pkt,
                                   int blocks_back, const char* msg){
        check(decoder->decode_opus_dred(reinterpret_cast<const char*>(pkt.data()),
                                        int32_t(pkt.size()), blocks_back,
                                        out.data(), frame * nchannels) < 0,
              msg);
    };
    check(decoder->decode_opus_dred(nullptr, int32_t(packets[2].size()), 1,
                                    out.data(), frame * nchannels) < 0,
          "DRED rejects null packet");
    expect_reject(std::vector<unsigned char>{}, 1, "DRED rejects empty packet");
    check(decoder->decode_opus_dred(packets[2].data(), int32_t(packets[2].size()), 0,
                                    out.data(), frame * nchannels) < 0,
          "DRED rejects zero blocks_back");
    check(decoder->decode_opus_dred(packets[2].data(), int32_t(packets[2].size()), 1,
                                    out.data(), 0) < 0,
          "DRED rejects zero sample count");
    for (size_t cut : {size_t(1), packets[2].size() / 2, packets[2].size() - 1}){
        std::vector<unsigned char> truncated(packets[2].begin(),
                                             packets[2].begin() + long(cut));
        expect_reject(truncated, 1, "DRED rejects truncated multistream packet");
    }
    std::vector<unsigned char> garbage(64, 0xFF);
    expect_reject(garbage, 1, "DRED rejects garbage packet");
    // Code 3 subpacket with count == 0 is malformed.
    std::vector<unsigned char> bad_count = {0x03, 0x00, 0x01, 0x02};
    expect_reject(bad_count, 1, "DRED rejects malformed code-3 frame count");
    // Padding chain using repeated 255 bytes must not overrun the packet.
    std::vector<unsigned char> padded(600, 0xAA);
    padded[0] = 0x03; // TOC: code 3
    padded[1] = 0x41; // count = 1, padding flag set, CBR
    padded[2] = 255;
    padded[3] = 255;
    padded[4] = 10;   // pad = 254 + 254 + 10 = 518
    padded[5] = 0x03; // self-delimited plain packet size
    expect_reject(padded, 1, "DRED handles p == 255 padding frame chain");
    std::vector<unsigned char> truncated_padding = {0x03, 0x41, 0xFF, 0xFF};
    expect_reject(truncated_padding, 1,
                  "DRED rejects truncated p == 255 padding chain");

    // Mono (1 channel) DRED recovery.
    {
        auto mono_chat = make_format(1, samplerate, frame);
        mono_chat.dred_duration = 100;
        mono_chat.packet_loss_perc = 10;
        mono_chat.inband_fec = 1;
        mono_chat.decoder_complexity = 10;
        char mono_settings[256] = {};
        const int mono_len = codec->serialize_format(
            reinterpret_cast<aoo_format&>(mono_chat), mono_settings, sizeof(mono_settings));
        check(mono_len == 32, "mono chat format serializes to 32 bytes");
        auto mono_encoder = codec->create_encoder();
        check(mono_encoder && mono_encoder->set_format(
                  reinterpret_cast<aoo_format&>(mono_chat)),
              "mono chat encoder accepts format");
        std::vector<std::vector<char>> mono_packets(6);
        bool mono_encoded = mono_encoder != nullptr;
        for (int k = 0; k < 6 && mono_encoded; ++k){
            auto pcm = make_pcm(k, frame, 1);
            char buf[4000];
            const int n = mono_encoder->encode(pcm.data(), frame, buf, sizeof(buf));
            mono_encoded = n > 0;
            if (mono_encoded) mono_packets[k].assign(buf, buf + n);
        }
        check(mono_encoded, "mono chat encode succeeds");
        auto mono_decoder = codec->create_decoder();
        if (mono_decoder){
            aoo_format f;
            std::memset(&f, 0, sizeof(f));
            f.codec = AOO_CODEC_OPUS;
            f.nchannels = 1;
            f.samplerate = samplerate;
            f.blocksize = frame;
            check(mono_decoder->read_format(f, mono_settings, mono_len) == 32,
                  "mono decoder reads chat format");
            check(mono_decoder->has_opus_dred(), "mono decoder reports DRED support");
            std::vector<float> mono_out(frame, 0.0f);
            check(mono_encoded &&
                  mono_decoder->decode(mono_packets[0].data(), int32_t(mono_packets[0].size()),
                                       mono_out.data(), frame) == frame,
                  "mono decode packet 0");
            const int ret = mono_encoded ?
                mono_decoder->decode_opus_dred(mono_packets[2].data(),
                                               int32_t(mono_packets[2].size()),
                                               1, mono_out.data(), frame) : -1;
            check(ret == frame, "DRED recovers a lost mono block");
            check(channel_has_energy(mono_out, 1, 0),
                  "mono DRED recovery produces non-silent audio");
        }
    }

    // More than two channels: 4 decoupled multistream channels.
    {
        const int channels4 = 4;
        auto chat4 = make_format(channels4, samplerate, frame);
        chat4.bitrate = 512000;
        chat4.dred_duration = 100;
        chat4.packet_loss_perc = 10;
        chat4.inband_fec = 1;
        chat4.decoder_complexity = 10;
        char settings4[256] = {};
        const int len4 = codec->serialize_format(
            reinterpret_cast<aoo_format&>(chat4), settings4, sizeof(settings4));
        check(len4 == 32, "4-channel chat format serializes to 32 bytes");
        auto encoder4 = codec->create_encoder();
        check(encoder4 && encoder4->set_format(reinterpret_cast<aoo_format&>(chat4)),
              "4-channel chat encoder accepts format");
        std::vector<std::vector<char>> packets4(6);
        bool encoded4 = encoder4 != nullptr;
        for (int k = 0; k < 6 && encoded4; ++k){
            auto pcm = make_pcm(k, frame, channels4);
            char buf[8000];
            const int n = encoder4->encode(pcm.data(), frame * channels4, buf, sizeof(buf));
            encoded4 = n > 0;
            if (encoded4) packets4[k].assign(buf, buf + n);
        }
        check(encoded4, "4-channel chat encode succeeds");
        auto decoder4 = codec->create_decoder();
        if (decoder4){
            aoo_format f;
            std::memset(&f, 0, sizeof(f));
            f.codec = AOO_CODEC_OPUS;
            f.nchannels = channels4;
            f.samplerate = samplerate;
            f.blocksize = frame;
            check(decoder4->read_format(f, settings4, len4) == 32,
                  "4-channel decoder reads chat format");
            check(decoder4->has_opus_dred(),
                  "4-channel decoder reports DRED support");
            std::vector<float> out4(frame * channels4, 0.0f);
            check(encoded4 &&
                  decoder4->decode(packets4[0].data(), int32_t(packets4[0].size()),
                                   out4.data(), frame * channels4) == frame,
                  "4-channel decode packet 0");
            const int ret = encoded4 ?
                decoder4->decode_opus_dred(packets4[3].data(),
                                           int32_t(packets4[3].size()),
                                           2, out4.data(), frame * channels4) : -1;
            check(ret == frame, "DRED recovers a two-block 4-channel gap");
            bool all_channels = true;
            for (int ch = 0; ch < channels4; ++ch){
                all_channels = all_channels && channel_has_energy(out4, channels4, ch);
            }
            check(all_channels, "4-channel DRED recovery fills every channel");
        }
    }

    // Music format has no DRED data to parse.
    {
        char music_settings[256] = {};
        const int len = codec->serialize_format(
            reinterpret_cast<aoo_format&>(music), music_settings, sizeof(music_settings));
        auto music_decoder = codec->create_decoder();
        if (music_decoder && len == 32){
            aoo_format f;
            std::memset(&f, 0, sizeof(f));
            f.codec = AOO_CODEC_OPUS;
            f.nchannels = nchannels;
            f.samplerate = samplerate;
            f.blocksize = frame;
            music_decoder->read_format(f, music_settings, len);
            check(!music_decoder->has_opus_dred(),
                  "music decoder reports no DRED support");
        }
    }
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
