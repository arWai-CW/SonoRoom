#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace sonoroom_playout {
    constexpr double min_resampler_rate_factor = 0.99;
    constexpr double max_resampler_rate_factor = 1.01;

    inline bool splice_covers_callback(int32_t contiguous_packets, double input_frames,
                                       int32_t packet_frames, int32_t packet_rate,
                                       int32_t callback_frames, int32_t callback_rate) {
        const auto fastest_source = packet_rate * max_resampler_rate_factor;
        const auto slowest_sink = callback_rate * min_resampler_rate_factor;
        return contiguous_packets >= 2
            && (input_frames + packet_frames) * (slowest_sink / fastest_source) >= callback_frames;
    }

    inline int32_t packets_retained_on_shrink(int32_t queued, int32_t capacity) {
        return std::min(queued, capacity - 1);
    }

    inline bool has_callback_reserve(int32_t queued_blocks, int32_t packet_frames, int32_t packet_rate,
                                     int32_t callback_frames, int32_t callback_rate) {
        return static_cast<int64_t>(queued_blocks) * packet_frames * callback_rate
            >= static_cast<int64_t>(callback_frames) * packet_rate;
    }

    struct source_layout {
        int32_t channels;
        int32_t samplerate;
        int32_t block_frames;

        bool matches(const source_layout& other) const {
            return channels == other.channels && samplerate == other.samplerate
                && block_frames == other.block_frames;
        }
    };

    class packet_arrival_jitter {
    public:
        void observe(int64_t arrival_us, int32_t sequence, int32_t packet_frames, int32_t rate, bool complete) {
            if (!complete || sequence <= sequence_){
                return;
            }
            if (sequence_ >= 0){
                const auto extra = arrival_us - arrival_us_ - int64_t(packet_frames) * 1000000 / rate;
                const auto bucket = std::clamp<int64_t>((extra + bucket_us - 1) / bucket_us, 0,
                                                        histogram_.size() - 1);
                if (count_ == history_.size()){
                    --histogram_[history_[index_]];
                } else {
                    ++count_;
                }
                history_[index_] = static_cast<uint8_t>(bucket);
                ++histogram_[bucket];
                index_ = (index_ + 1) % history_.size();
                if (count_ == history_.size() && index_ % 32 == 0){
                    auto rank = (99 * count_ + 99) / 100;
                    for (size_t i = 0; i < histogram_.size(); ++i){
                        if (rank <= histogram_[i]){
                            p99_us_ = static_cast<int32_t>(i) * bucket_us;
                            break;
                        }
                        rank -= histogram_[i];
                    }
                }
            }
            arrival_us_ = arrival_us;
            sequence_ = sequence;
        }

        int32_t p99_us() const { return p99_us_; }

    private:
        static constexpr int32_t bucket_us = 250;
        std::array<uint8_t, 256> history_{};
        std::array<uint16_t, 256> histogram_{};
        size_t index_ = 0;
        size_t count_ = 0;
        int64_t arrival_us_ = 0;
        int32_t sequence_ = -1;
        int32_t p99_us_ = -1;
    };

    class reserve_drain {
    public:
        bool advance(int32_t packets, int32_t pcm_frames, int32_t packet_frames, int32_t packet_rate,
                     int32_t callback_frames, int32_t callback_rate, int32_t jitter_us) {
            cooldown_ = std::max(0, cooldown_ - callback_frames);
            const auto reserve = int64_t(packets - 1) * packet_frames * callback_rate
                + int64_t(pcm_frames) * packet_rate;
            const auto target = int64_t(callback_frames) * packet_rate
                + (int64_t(jitter_us) * callback_rate * packet_rate + 999999) / 1000000;
            const bool excess = jitter_us >= 0 && reserve >= target;
            sustained_ = excess ? std::min(callback_rate / 10, sustained_ + callback_frames) : 0;
            return sustained_ >= callback_rate / 10 && cooldown_ == 0;
        }

        void cut(int32_t rate) { cooldown_ = rate / 32; }

    private:
        int32_t sustained_ = 0;
        int32_t cooldown_ = 0;
    };

    template <class Sample>
    void splice_packet(const Sample* head, const Sample* next, Sample* output,
                       int32_t frames, int32_t overlap, int32_t channels) {
        for (int32_t frame = 0; frame < overlap; ++frame){
            const auto mix = Sample(frame) / (overlap - 1);
            for (int32_t channel = 0; channel < channels; ++channel){
                const auto i = frame * channels + channel;
                output[i] = (1 - mix) * head[i] + mix * next[i];
            }
        }
        std::copy(next + overlap * channels, next + frames * channels,
                  output + overlap * channels);
    }

    template <class Sample>
    class short_gap_concealer {
    public:
        bool setup(int32_t block_frames, int32_t channels, int32_t samplerate, bool preserve_history = false) {
            if (preserve_history && channels == channels_ && samplerate == samplerate_
                && history_.size() == static_cast<size_t>(block_frames) * channels && can_conceal()){
                return true;
            }
            history_.resize(block_frames * channels);
            last_concealed_.resize(channels);
            channels_ = channels;
            samplerate_ = samplerate;
            short_limit_ = samplerate * 20 / 1000;
            limit_ = samplerate * 100 / 1000;
            blend_ = std::max(1, samplerate / 500);
            recovery_tail_.resize(static_cast<size_t>(blend_) * channels);
            reset();
            return false;
        }

        void reset() {
            last_frames_ = 0;
            concealed_ = 0;
            recovery_frames_left_ = 0;
            last_frame_used_codec_ = false;
        }

        bool can_conceal() const {
            return last_frames_ > 0 && concealed_ < limit_;
        }

        bool recovering() const { return concealed_ > 0 || recovery_frames_left_ > 0; }

        bool needs_codec(int32_t frames) const {
            return concealed_ + frames > short_limit_ - blend_;
        }
        int32_t samplerate() const { return samplerate_; }

        void conceal(Sample* output, int32_t frames, const Sample* plc = nullptr) {
            recovery_frames_left_ = 0;
            const auto codec_blend_start = short_limit_ - blend_;
            for (int32_t frame = 0; frame < frames; ++frame){
                const auto position = concealed_ + frame;
                const auto mix = plc ? Sample(0.75) * std::clamp(
                    Sample(position - codec_blend_start) / blend_, Sample(0), Sample(1)) : Sample(0);
                for (int32_t channel = 0; channel < channels_; ++channel){
                    const auto index = frame * channels_ + channel;
                    const auto codec = plc ? plc[index] * tail_gain(position) : Sample(0);
                    output[index] = last_concealed_[channel] =
                        (1 - mix) * reflected(position, channel) + mix * codec;
                }
            }
            concealed_ += frames;
            if (frames > 0){
                last_frame_used_codec_ = plc && concealed_ - 1 > codec_blend_start;
            }
        }

        void remember_and_blend(Sample* samples, int32_t frames) {
            if (frames <= 0 || static_cast<size_t>(frames) * channels_ > history_.size()){
                reset();
                return;
            }
            if (concealed_ > 0){
                for (int32_t frame = 0; frame < blend_; ++frame){
                    for (int32_t channel = 0; channel < channels_; ++channel){
                        recovery_tail_[frame * channels_ + channel] =
                            (last_frame_used_codec_ || concealed_ >= short_limit_) ? last_concealed_[channel]
                            : reflected(concealed_ + frame, channel);
                    }
                }
                recovery_frames_left_ = blend_;
                concealed_ = 0;
            }
            const auto count = std::min(frames, recovery_frames_left_);
            const auto start = blend_ - recovery_frames_left_;
            for (int32_t frame = 0; frame < count; ++frame){
                const auto mix = Sample(start + frame + 1) / blend_;
                for (int32_t channel = 0; channel < channels_; ++channel){
                    auto& sample = samples[frame * channels_ + channel];
                    const auto previous = recovery_tail_[(start + frame) * channels_ + channel];
                    sample = sample * mix + (1 - mix) * previous;
                }
            }
            recovery_frames_left_ -= count;
            std::copy_n(samples, frames * channels_, history_.begin());
            last_frames_ = frames;
        }

    private:
        Sample tail_gain(int32_t position) const {
            return Sample(std::clamp(limit_ - position, 0, 5 * blend_)) / (5 * blend_);
        }

        Sample reflected(int32_t position, int32_t channel) const {
            const auto phase = position % (2 * last_frames_);
            const auto frame = phase < last_frames_ ? last_frames_ - 1 - phase : phase - last_frames_;
            return tail_gain(position) * history_[frame * channels_ + channel];
        }

        std::vector<Sample> history_;
        std::vector<Sample> last_concealed_;
        std::vector<Sample> recovery_tail_;
        int32_t channels_ = 0;
        int32_t samplerate_ = 0;
        int32_t short_limit_ = 0;
        int32_t limit_ = 0;
        int32_t blend_ = 1;
        int32_t last_frames_ = 0;
        int32_t concealed_ = 0;
        int32_t recovery_frames_left_ = 0;
        bool last_frame_used_codec_ = false;
    };
}
