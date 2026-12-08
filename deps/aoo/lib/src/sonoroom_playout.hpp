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
            last_concealed_.resize(channels);
            channels_ = channels;
            samplerate_ = samplerate;
            short_limit_ = samplerate * 20 / 1000;
            limit_ = samplerate * 100 / 1000;
            blend_ = std::max(1, samplerate / 500);
            reset();
            return false;
        }

        void reset() {
            last_frames_ = 0;
            concealed_ = 0;
            last_frame_used_codec_ = false;
        }

        bool can_conceal() const {
            return last_frames_ > 0 && concealed_ < limit_;
        }

        bool needs_codec(int32_t frames) const {
            return concealed_ + frames > short_limit_ - blend_;
        }
        int32_t samplerate() const { return samplerate_; }

        void conceal(Sample* output, int32_t frames, const Sample* plc = nullptr) {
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
                const auto blend = std::min(frames, blend_);
                for (int32_t frame = 0; frame < blend; ++frame){
                    const auto mix = Sample(frame + 1) / blend;
                    for (int32_t channel = 0; channel < channels_; ++channel){
                        auto& sample = samples[frame * channels_ + channel];
                        const auto previous = (last_frame_used_codec_ || concealed_ >= short_limit_) ? last_concealed_[channel]
                            : reflected(concealed_ + frame, channel);
                        sample = sample * mix + (1 - mix) * previous;
                    }
                }
            }
            std::copy_n(samples, frames * channels_, history_.begin());
            last_frames_ = frames;
            concealed_ = 0;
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
        int32_t channels_ = 0;
        int32_t samplerate_ = 0;
        int32_t short_limit_ = 0;
        int32_t limit_ = 0;
        int32_t blend_ = 1;
        int32_t last_frames_ = 0;
        int32_t concealed_ = 0;
        bool last_frame_used_codec_ = false;
    };
}
