#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sonoroom_playout {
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

    template <class Sample>
    class short_gap_concealer {
    public:
        bool setup(int32_t block_frames, int32_t channels, int32_t samplerate, bool preserve_history = false) {
            if (preserve_history && channels == channels_ && samplerate == samplerate_
                && history_.size() == static_cast<size_t>(block_frames) * channels && can_conceal()){
                return true;
            }
            history_.resize(block_frames * channels);
            channels_ = channels;
            samplerate_ = samplerate;
            limit_ = samplerate * gap_limit_ms / 1000;
            blend_ = std::max(1, samplerate / 500);
            reset();
            return false;
        }

        void reset() {
            last_frames_ = 0;
            concealed_ = 0;
        }

        bool can_conceal() const {
            return last_frames_ > 0 && concealed_ < limit_;
        }

        void conceal(Sample* output, int32_t frames) {
            for (int32_t frame = 0; frame < frames; ++frame){
                for (int32_t channel = 0; channel < channels_; ++channel){
                    output[frame * channels_ + channel] = reflected(concealed_ + frame, channel);
                }
            }
            concealed_ += frames;
        }

        void remember_and_blend(Sample* samples, int32_t frames) {
            if (frames <= 0 || static_cast<size_t>(frames) * channels_ > history_.size()){
                reset();
                return;
            }
            if (concealed_ > 0){
                const auto blend = std::min(frames, blend_);
                for (int32_t frame = 0; frame < blend; ++frame){
                    const auto mix = Sample(frame + 1) / blend;
                    for (int32_t channel = 0; channel < channels_; ++channel){
                        auto& sample = samples[frame * channels_ + channel];
                        sample = sample * mix + (1 - mix) * reflected(concealed_ + frame, channel);
                    }
                }
            }
            std::copy_n(samples, frames * channels_, history_.begin());
            last_frames_ = frames;
            concealed_ = 0;
        }

    private:
        static constexpr int32_t gap_limit_ms = 20;

        Sample reflected(int32_t position, int32_t channel) const {
            if (position >= limit_){
                return 0;
            }
            const auto phase = position % (2 * last_frames_);
            const auto frame = phase < last_frames_ ? last_frames_ - 1 - phase : phase - last_frames_;
            const auto gain = Sample(std::min(limit_ - position, blend_)) / blend_;
            return gain * history_[frame * channels_ + channel];
        }

        std::vector<Sample> history_;
        int32_t channels_ = 0;
        int32_t samplerate_ = 0;
        int32_t limit_ = 0;
        int32_t blend_ = 1;
        int32_t last_frames_ = 0;
        int32_t concealed_ = 0;
    };
}
