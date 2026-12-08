#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sonoroom_playout {
    class backlog_cut_gate {
    public:
        bool advance(bool above_target, bool playing, int32_t frames, int32_t rate) {
            cooldown_ = std::max(0, cooldown_ - frames);
            sustained_ = above_target && playing ? std::min(rate / 5, sustained_ + frames) : 0;
            return above_target && playing && sustained_ >= rate / 5 && cooldown_ == 0;
        }

        void cut(int32_t rate) { cooldown_ = (rate + 9) / 10; }

    private:
        int32_t sustained_ = 0;
        int32_t cooldown_ = 0;
    };

    template <class Block>
    int32_t quietest_cut(int32_t blocks, int32_t samples, Block block) {
        int32_t best = -1;
        double minimum = 0;
        for (int32_t i = 0; i + 1 < blocks; ++i){
            auto pcm = block(i);
            double energy = 0;
            for (int32_t j = 0; j < samples; ++j){
                energy += double(pcm[j]) * pcm[j];
            }
            if (best < 0 || energy < minimum){
                best = i;
                minimum = energy;
            }
        }
        return best;
    }

    template <class Sample>
    void join_cut(const Sample* removed, const Sample* next, Sample* output,
                  int32_t frames, int32_t overlap, int32_t channels) {
        for (int32_t frame = 0; frame < overlap; ++frame){
            const auto mix = double(frame) / (overlap - 1);
            const auto out = Sample(std::sqrt(1.0 - mix));
            const auto in = Sample(std::sqrt(mix));
            for (int32_t channel = 0; channel < channels; ++channel){
                const auto i = frame * channels + channel;
                output[i] = out * removed[i] + in * next[i];
            }
        }
        std::copy(next + overlap * channels, next + frames * channels,
                  output + overlap * channels);
    }

    inline int32_t packets_retained_on_shrink(int32_t queued, int32_t capacity) {
        return std::min(queued, capacity - 1);
    }

    inline bool has_callback_reserve(int32_t queued_blocks, int32_t packet_frames, int32_t packet_rate,
                                     int32_t callback_frames, int32_t callback_rate) {
        return static_cast<int64_t>(queued_blocks) * packet_frames * callback_rate
            >= static_cast<int64_t>(callback_frames) * packet_rate;
    }

    template <class Sample>
    class short_gap_concealer {
    public:
        void setup(int32_t block_frames, int32_t channels, int32_t samplerate) {
            history_.resize(block_frames * channels);
            last_concealed_.resize(channels);
            channels_ = channels;
            samplerate_ = samplerate;
            short_limit_ = samplerate * 20 / 1000;
            limit_ = samplerate * 100 / 1000;
            blend_ = std::max(1, samplerate / 500);
            reset();
        }

        void reset() {
            last_frames_ = 0;
            concealed_ = 0;
        }

        bool can_conceal() const {
            return last_frames_ > 0 && concealed_ < limit_;
        }

        bool recovering() const { return concealed_ != 0; }

        bool needs_codec(int32_t frames) const {
            return concealed_ + frames > short_limit_ - blend_;
        }
        int32_t samplerate() const { return samplerate_; }

        void conceal(Sample* output, int32_t frames, const Sample* plc = nullptr) {
            for (int32_t frame = 0; frame < frames; ++frame){
                const auto position = concealed_ + frame;
                const auto mix = plc ? Sample(0.25) * std::clamp(
                    Sample(position - short_limit_ + blend_) / blend_, Sample(0), Sample(1)) : Sample(0);
                for (int32_t channel = 0; channel < channels_; ++channel){
                    const auto index = frame * channels_ + channel;
                    const auto codec = plc ? plc[index] * tail_gain(position) : Sample(0);
                    output[index] = last_concealed_[channel] =
                        (1 - mix) * reflected(position, channel) + mix * codec;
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
                    const auto previous = concealed_ >= short_limit_ ? last_concealed_[channel]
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
    };
}
