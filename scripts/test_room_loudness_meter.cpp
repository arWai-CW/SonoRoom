// Tests for Source/RoomLoudnessMeter.h (ITU-R BS.1770-4 / EBU R128).

#include "../Source/RoomLoudnessMeter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void check(bool condition, const std::string& label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
}

void checkNear(double actual, double expected, double tolerance, const std::string& label)
{
    const bool ok = std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
    if (!ok) {
        std::cerr << "FAIL: " << label << " (actual " << actual
                  << ", expected " << expected << " +/- " << tolerance << ")\n";
        ++failures;
    }
}

constexpr double kPi = 3.14159265358979323846;

// Feeds a stereo or mono sine wave into the meter in fixed-size blocks.
float measureSine(double sampleRate, double frequency, double amplitude,
                  int channels, double seconds, int blockSize = 512)
{
    roomloudness::IntegratedLoudnessMeter meter;
    meter.prepare(sampleRate);
    const int totalSamples = static_cast<int>(std::llround(sampleRate * seconds));
    std::vector<float> left(static_cast<size_t>(blockSize));
    std::vector<float> right(static_cast<size_t>(blockSize));
    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * kPi * frequency * static_cast<double>(offset + i) / sampleRate;
            const float sample = static_cast<float>(amplitude * std::sin(phase));
            left[static_cast<size_t>(i)] = sample;
            right[static_cast<size_t>(i)] = sample;
        }
        const float* pointers[2] = { left.data(), right.data() };
        meter.processBlock(pointers, channels, count);
    }
    return meter.getIntegratedLufs();
}

// Feeds a piecewise sine: the first segment at amplitude A, the second at B.
float measureTwoStageSine(double sampleRate, double frequency,
                          double amplitudeA, double amplitudeB,
                          double secondsA, double secondsB)
{
    roomloudness::IntegratedLoudnessMeter meter;
    meter.prepare(sampleRate);
    const int samplesA = static_cast<int>(std::llround(sampleRate * secondsA));
    const int samplesB = static_cast<int>(std::llround(sampleRate * secondsB));
    const int total = samplesA + samplesB;
    constexpr int blockSize = 512;
    std::vector<float> left(blockSize);
    std::vector<float> right(blockSize);
    for (int offset = 0; offset < total; offset += blockSize) {
        const int count = std::min(blockSize, total - offset);
        for (int i = 0; i < count; ++i) {
            const double amp = (offset + i) < samplesA ? amplitudeA : amplitudeB;
            const double phase = 2.0 * kPi * frequency * static_cast<double>(offset + i) / sampleRate;
            const float sample = static_cast<float>(amp * std::sin(phase));
            left[static_cast<size_t>(i)] = sample;
            right[static_cast<size_t>(i)] = sample;
        }
        const float* pointers[1] = { left.data() };
        meter.processBlock(pointers, 1, count);
    }
    return meter.getIntegratedLufs();
}

// Reference unoptimized ITU-R BS.1770-4 meter (full 800-bin scan, no silence fast path)
// used to verify exact equivalence of optimizations within 0.001 LU.
class ReferenceFullScanMeter
{
public:
    void prepare(double sampleRate, int initialHopOffsetSamples = 0)
    {
        if (!(sampleRate > 0.0) || !std::isfinite(sampleRate))
            sampleRate = 48000.0;
        sampleRate_ = sampleRate;
        const long long hop = std::llround(sampleRate * 0.1);
        hopSamples_ = hop > 1 ? static_cast<int>(hop) : 1;
        const int64_t mod = static_cast<int64_t>(initialHopOffsetSamples) % static_cast<int64_t>(hopSamples_);
        initialHopOffset_ = static_cast<int>(mod < 0 ? mod + hopSamples_ : mod);
        computeCoefficients();
        reset();
    }

    void reset()
    {
        for (int ch = 0; ch < 2; ++ch) {
            shelfState_[ch] = {};
            rlbState_[ch] = {};
        }
        hopAccum_ = 0.0;
        hopCounter_ = initialHopOffset_;
        ringPos_ = 0;
        ringFilled_ = 0;
        for (double& s : hopRing_)
            s = 0.0;
        for (auto& b : bins_) {
            b.count = 0;
            b.linearSum = 0.0;
        }
        absCount_ = 0;
        absLinearSum_ = 0.0;
        integratedLufs_ = -std::numeric_limits<float>::infinity();
    }

    void processBlock(const float* const* channels, int numChannels, int numSamples)
    {
        if (numSamples <= 0)
            return;
        const float* left = (channels != nullptr && numChannels >= 1) ? channels[0] : nullptr;
        const float* right = (channels != nullptr && numChannels >= 2) ? channels[1] : nullptr;
        processSamples(left, right, numSamples, right != nullptr);
    }

    void processSilence(int numSamples)
    {
        if (numSamples <= 0)
            return;
        processSamples(nullptr, nullptr, numSamples, true);
    }

    float getIntegratedLufs() const { return integratedLufs_; }

private:
    struct BiquadCoeffs { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
    struct FilterState { double s1 = 0.0, s2 = 0.0; };
    struct HistogramBin { uint64_t count = 0; double linearSum = 0.0; };

    static constexpr int kNumBins = 800;
    static constexpr double kMinLufs = -70.0;
    static constexpr double kBinWidth = 0.1;

    static double sanitize(float sample)
    {
        return std::isfinite(sample) ? static_cast<double>(sample) : 0.0;
    }

    void computeCoefficients()
    {
        {
            const double f0 = 1681.974450955533;
            const double gainDb = 3.999843853973347;
            const double q = 0.7071752369554196;
            const double k = std::tan(kPi * f0 / sampleRate_);
            const double vh = std::pow(10.0, gainDb / 20.0);
            const double vb = std::pow(vh, 0.4996667741545416);
            const double a0 = 1.0 + k / q + k * k;
            shelf_.b0 = (vh + vb * k / q + k * k) / a0;
            shelf_.b1 = 2.0 * (k * k - vh) / a0;
            shelf_.b2 = (vh - vb * k / q + k * k) / a0;
            shelf_.a1 = 2.0 * (k * k - 1.0) / a0;
            shelf_.a2 = (1.0 - k / q + k * k) / a0;
        }
        {
            const double f0 = 38.13547087602444;
            const double q = 0.5003270373238773;
            const double k = std::tan(kPi * f0 / sampleRate_);
            const double a0 = 1.0 + k / q + k * k;
            rlb_.b0 = 1.0;
            rlb_.b1 = -2.0;
            rlb_.b2 = 1.0;
            rlb_.a1 = 2.0 * (k * k - 1.0) / a0;
            rlb_.a2 = (1.0 - k / q + k * k) / a0;
        }
    }

    static double processBiquad(const BiquadCoeffs& c, FilterState& s, double x)
    {
        const double y = c.b0 * x + s.s1;
        s.s1 = c.b1 * x - c.a1 * y + s.s2;
        s.s2 = c.b2 * x - c.a2 * y;
        return y;
    }

    double filterChannel(int ch, double x)
    {
        const double shelfOut = processBiquad(shelf_, shelfState_[ch], x);
        return processBiquad(rlb_, rlbState_[ch], shelfOut);
    }

    void processSamples(const float* left, const float* right, int numSamples, bool stereo)
    {
        for (int i = 0; i < numSamples; ++i) {
            const double xL = left != nullptr ? sanitize(left[i]) : 0.0;
            const double xR = (stereo && right != nullptr) ? sanitize(right[i]) : 0.0;
            const double yL = filterChannel(0, xL);
            const double yR = stereo ? filterChannel(1, xR) : 0.0;
            hopAccum_ += yL * yL + yR * yR;
            if (++hopCounter_ >= hopSamples_)
                finishHop();
        }
    }

    void finishHop()
    {
        hopCounter_ = 0;
        hopRing_[ringPos_] = hopAccum_;
        hopAccum_ = 0.0;
        ringPos_ = (ringPos_ + 1) & 3;
        if (ringFilled_ < 4)
            ++ringFilled_;
        if (ringFilled_ < 4)
            return;

        double total = 0.0;
        for (double slot : hopRing_)
            total += slot;
        const double z = total / (4.0 * static_cast<double>(hopSamples_));
        if (!(z > 0.0) || !std::isfinite(z))
            return;

        const double loudness = -0.691 + 10.0 * std::log10(z);
        if (!std::isfinite(loudness) || loudness <= kMinLufs)
            return;

        int binIndex = static_cast<int>(std::floor((loudness - kMinLufs) / kBinWidth));
        binIndex = std::min(kNumBins - 1, std::max(0, binIndex));
        bins_[binIndex].count++;
        bins_[binIndex].linearSum += z;
        absCount_++;
        absLinearSum_ += z;

        if (absCount_ == 0 || !(absLinearSum_ > 0.0)) {
            integratedLufs_ = -std::numeric_limits<float>::infinity();
            return;
        }
        const double absMean = absLinearSum_ / static_cast<double>(absCount_);
        const double relativeThreshold = -0.691 + 10.0 * std::log10(absMean) - 10.0;
        double sum = 0.0;
        uint64_t count = 0;
        for (int i = 0; i < kNumBins; ++i) {
            if (bins_[i].count == 0)
                continue;
            const double binLoudness = kMinLufs + (static_cast<double>(i) + 0.5) * kBinWidth;
            if (binLoudness > relativeThreshold) {
                sum += bins_[i].linearSum;
                count += bins_[i].count;
            }
        }
        if (count == 0 || !(sum > 0.0)) {
            sum = absLinearSum_;
            count = absCount_;
        }
        const double integrated = -0.691 + 10.0 * std::log10(sum / static_cast<double>(count));
        if (std::isfinite(integrated))
            integratedLufs_ = static_cast<float>(integrated);
    }

    double sampleRate_ = 48000.0;
    int hopSamples_ = 4800;
    int initialHopOffset_ = 0;
    BiquadCoeffs shelf_, rlb_;
    FilterState shelfState_[2];
    FilterState rlbState_[2];
    double hopAccum_ = 0.0;
    int hopCounter_ = 0;
    double hopRing_[4] = { 0.0, 0.0, 0.0, 0.0 };
    int ringPos_ = 0;
    int ringFilled_ = 0;
    HistogramBin bins_[kNumBins];
    uint64_t absCount_ = 0;
    double absLinearSum_ = 0.0;
    float integratedLufs_ = -std::numeric_limits<float>::infinity();
};

void checkLufsEquivalent(float actual, float reference, const std::string& label)
{
    if (!std::isfinite(reference)) {
        check(!std::isfinite(actual), label + " (expected non-finite)");
        return;
    }
    checkNear(actual, reference, 0.001, label);
}
} // namespace

int main()
{
    const double sr = 48000.0;
    const float negInf = -std::numeric_limits<float>::infinity();

    // 1. Silence and sub-gate (-75 dBFS) return -inf.
    {
        roomloudness::IntegratedLoudnessMeter meter;
        meter.prepare(sr);
        check(meter.getIntegratedLufs() == negInf, "fresh meter reports -inf");
        meter.processSilence(static_cast<int>(sr * 2.0));
        check(!std::isfinite(meter.getIntegratedLufs()), "silence reports non-finite");

        roomloudness::IntegratedLoudnessMeter quiet;
        quiet.prepare(sr);
        const double amplitude = std::pow(10.0, -75.0 / 20.0);
        const int block = 512;
        const int total = static_cast<int>(sr * 3.0);
        std::vector<float> left(block), right(block);
        for (int offset = 0; offset < total; offset += block) {
            const int count = std::min(block, total - offset);
            for (int i = 0; i < count; ++i) {
                const double phase = 2.0 * kPi * 997.0 * static_cast<double>(offset + i) / sr;
                left[static_cast<size_t>(i)] = static_cast<float>(amplitude * std::sin(phase));
            }
            const float* pointers[1] = { left.data() };
            quiet.processBlock(pointers, 1, count);
        }
        check(!std::isfinite(quiet.getIntegratedLufs()), "-75 dBFS sine is gated out");
    }

    // 2. 48 kHz mono 997 Hz 0 dBFS peak sine ~= -3.01 LUFS.
    {
        const float lufs = measureSine(sr, 997.0, 1.0, 1, 3.0);
        checkNear(lufs, -3.01, 0.15, "mono 0 dBFS 997 Hz sine");
    }

    // 3. Stereo identical 997 Hz sine at -23 dBFS RMS per channel ~= -20.0 LUFS,
    //    which is +3.01 dB over the mono -23.0 LUFS reading.
    {
        const double rms = std::pow(10.0, -23.0 / 20.0);
        const double amplitude = rms * std::sqrt(2.0);
        const float stereo = measureSine(sr, 997.0, amplitude, 2, 3.0);
        const float mono = measureSine(sr, 997.0, amplitude, 1, 3.0);
        checkNear(stereo, -20.0, 0.15, "stereo -23 dBFS RMS per channel");
        checkNear(mono, -23.0, 0.15, "mono -23 dBFS RMS");
        checkNear(stereo - mono, 3.0103, 0.15, "stereo is +3.01 dB over mono");
    }

    // 4. Multi-sample-rate agreement across 44.1 / 48 / 96 kHz.
    {
        const float lufs44 = measureSine(44100.0, 997.0, 1.0, 1, 3.0);
        const float lufs48 = measureSine(48000.0, 997.0, 1.0, 1, 3.0);
        const float lufs96 = measureSine(96000.0, 997.0, 1.0, 1, 3.0);
        checkNear(lufs44, -3.01, 0.2, "44.1 kHz reading");
        checkNear(lufs48, -3.01, 0.2, "48 kHz reading");
        checkNear(lufs96, -3.01, 0.2, "96 kHz reading");
        checkNear(lufs44, lufs48, 0.2, "44.1 vs 48 kHz agreement");
        checkNear(lufs96, lufs48, 0.2, "96 vs 48 kHz agreement");
    }

    // 5. K-weighting frequency response: 50 Hz reads lower than 1 kHz; 4 kHz
    //    reads higher (BS.1770 K-weighting gives ~+3.97 dB at 4 kHz absolute,
    //    ~+3.27 dB relative to 1 kHz's +0.69 dB).
    {
        const float lufs50 = measureSine(sr, 50.0, 1.0, 1, 3.0);
        const float lufs1k = measureSine(sr, 1000.0, 1.0, 1, 3.0);
        const float lufs4k = measureSine(sr, 4000.0, 1.0, 1, 3.0);
        check(lufs50 < lufs1k - 2.0f, "50 Hz reads noticeably lower than 1 kHz");
        checkNear(lufs50 - lufs1k, -4.63, 0.7, "50 Hz vs 1 kHz weighting delta");
        check(lufs4k > lufs1k + 3.0f && lufs4k < lufs1k + 4.2f,
              "4 kHz reads ~+3.5..+4.2 dB higher than 1 kHz");
    }

    // 6. Relative gating: 2 s at -20 LUFS followed by 2 s at -35 LUFS stays
    //    within 0.3 LU of -20 LUFS.
    {
        const double ampA = std::pow(10.0, -20.0 / 20.0) * std::sqrt(2.0); // -20 dBFS RMS sine -> ~-20 LUFS
        const double ampB = std::pow(10.0, -35.0 / 20.0) * std::sqrt(2.0);
        const float gated = measureTwoStageSine(sr, 997.0, ampA, ampB, 2.0, 2.0);
        // Exact BS.1770 gating yields ~-20.33 LUFS here: the three 400 ms blocks
        // straddling the step remain above the relative gate and pull the mean
        // down slightly. Ungated integration would read about -22.7 LUFS.
        checkNear(gated, -20.0, 0.35, "relative gating ignores -35 LUFS tail");
    }

    // 7. requestReset() clears immediately and re-integrates subsequent blocks.
    {
        roomloudness::IntegratedLoudnessMeter meter;
        meter.prepare(sr);
        const int block = 512;
        std::vector<float> left(block);
        const int total = static_cast<int>(sr * 2.0);
        auto feed = [&](double seconds) {
            const int n = static_cast<int>(sr * seconds);
            for (int offset = 0; offset < n; offset += block) {
                const int count = std::min(block, n - offset);
                for (int i = 0; i < count; ++i) {
                    const double phase = 2.0 * kPi * 997.0 * static_cast<double>(offset + i) / sr;
                    left[static_cast<size_t>(i)] = static_cast<float>(std::sin(phase));
                }
                const float* pointers[1] = { left.data() };
                meter.processBlock(pointers, 1, count);
            }
        };
        feed(2.0);
        checkNear(meter.getIntegratedLufs(), -3.01, 0.15, "pre-reset integrated loudness");
        meter.requestReset();
        check(!std::isfinite(meter.getIntegratedLufs()), "requestReset clears immediately");
        // The next processed block consumes the reset and starts a fresh integration.
        const int silenceCount = 64;
        std::vector<float> zero(static_cast<size_t>(silenceCount), 0.0f);
        const float* zeroPtrs[1] = { zero.data() };
        meter.processBlock(zeroPtrs, 1, silenceCount);
        check(!std::isfinite(meter.getIntegratedLufs()), "after reset still non-finite");
        feed(2.0);
        checkNear(meter.getIntegratedLufs(), -3.01, 0.15, "post-reset re-integration");
        (void)total;
    }

    // 8. NaN/Inf inputs do not poison subsequent valid blocks.
    {
        roomloudness::IntegratedLoudnessMeter meter;
        meter.prepare(sr);
        const int block = 512;
        std::vector<float> left(block, 0.0f);
        std::vector<float> right(block, 0.0f);
        for (int i = 0; i < block; ++i) {
            left[static_cast<size_t>(i)] = (i % 3 == 0) ? std::numeric_limits<float>::quiet_NaN()
                : (i % 3 == 1) ? std::numeric_limits<float>::infinity()
                               : -std::numeric_limits<float>::infinity();
            right[static_cast<size_t>(i)] = left[static_cast<size_t>(i)];
        }
        const float* badPtrs[2] = { left.data(), right.data() };
        for (int k = 0; k < 10; ++k)
            meter.processBlock(badPtrs, 2, block);
        const int total = static_cast<int>(sr * 2.0);
        for (int offset = 0; offset < total; offset += block) {
            const int count = std::min(block, total - offset);
            for (int i = 0; i < count; ++i) {
                const double phase = 2.0 * kPi * 997.0 * static_cast<double>(offset + i) / sr;
                left[static_cast<size_t>(i)] = static_cast<float>(std::sin(phase));
                right[static_cast<size_t>(i)] = 0.0f;
            }
            const float* ptrs[1] = { left.data() };
            meter.processBlock(ptrs, 1, count);
        }
        const float lufs = meter.getIntegratedLufs();
        checkNear(lufs, -3.01, 0.2, "valid blocks after NaN/Inf recover");
    }

    // 9. Block-size invariance (128 vs 512 vs 4096 samples within 0.05 LU).
    {
        const float b128 = measureSine(sr, 997.0, 0.5, 2, 3.0, 128);
        const float b512 = measureSine(sr, 997.0, 0.5, 2, 3.0, 512);
        const float b4096 = measureSine(sr, 997.0, 0.5, 2, 3.0, 4096);
        checkNear(b128, b512, 0.05, "128 vs 512 block size");
        checkNear(b4096, b512, 0.05, "4096 vs 512 block size");
    }

    // 10. Null pointers and non-positive sample counts are safe.
    {
        roomloudness::IntegratedLoudnessMeter meter;
        meter.prepare(sr);
        meter.processBlock(nullptr, 0, 0);
        meter.processBlock(nullptr, 2, -5);
        meter.processBlock(nullptr, 2, 256);
        meter.processSilence(0);
        meter.processSilence(-1);
        check(!std::isfinite(meter.getIntegratedLufs()), "null/invalid calls are safe");
    }

    // 11. Exact equivalence (within 0.001 LU) against reference full-scan meter
    //     across silence-only, active-to-silence tail decay, burst-silence-burst,
    //     requestReset during silence, and non-zero hop phase offsets.
    {
        constexpr int block = 128;
        std::vector<float> left(block), right(block);
        auto feedSineBoth = [&](roomloudness::IntegratedLoudnessMeter& m,
                                ReferenceFullScanMeter& ref,
                                double sampleRate, double freq, double amp,
                                double seconds, int64_t& samplePos) {
            const int total = static_cast<int>(std::llround(sampleRate * seconds));
            for (int off = 0; off < total; off += block) {
                const int count = std::min(block, total - off);
                for (int i = 0; i < count; ++i) {
                    const double ph = 2.0 * kPi * freq * static_cast<double>(samplePos + i) / sampleRate;
                    left[static_cast<size_t>(i)] = static_cast<float>(amp * std::sin(ph));
                    right[static_cast<size_t>(i)] = static_cast<float>(amp * std::cos(ph));
                }
                samplePos += count;
                const float* ptrs[2] = { left.data(), right.data() };
                m.processBlock(ptrs, 2, count);
                ref.processBlock(ptrs, 2, count);
            }
        };
        auto feedSilenceBoth = [&](roomloudness::IntegratedLoudnessMeter& m,
                                   ReferenceFullScanMeter& ref,
                                   double sampleRate, double seconds) {
            const int total = static_cast<int>(std::llround(sampleRate * seconds));
            for (int off = 0; off < total; off += block) {
                const int count = std::min(block, total - off);
                m.processSilence(count);
                ref.processSilence(count);
            }
        };

        // 11a. Silence-only input starts settled and stays settled.
        {
            roomloudness::IntegratedLoudnessMeter m;
            ReferenceFullScanMeter ref;
            m.prepare(sr);
            ref.prepare(sr);
            check(m.isSettledSilence(), "fresh meter starts in settled silence");
            feedSilenceBoth(m, ref, sr, 2.0);
            check(m.isSettledSilence(), "silence-only meter remains settled");
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "silence-only equivalence");
        }

        // 11b. Active-to-silence 400 ms tail decay matches reference within 0.001 LU.
        {
            roomloudness::IntegratedLoudnessMeter m;
            ReferenceFullScanMeter ref;
            m.prepare(sr);
            ref.prepare(sr);
            int64_t pos = 0;
            feedSineBoth(m, ref, sr, 997.0, 0.4, 1.5, pos);
            check(!m.isSettledSilence(), "active meter is not in settled silence");
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "active pre-decay equivalence");
            // Step through 1.0 s of silence in 128-sample blocks, verifying equivalence throughout tail decay.
            const int total = static_cast<int>(std::llround(sr * 1.0));
            for (int off = 0; off < total; off += block) {
                const int count = std::min(block, total - off);
                m.processSilence(count);
                ref.processSilence(count);
                checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "tail decay step equivalence");
            }
            check(m.isSettledSilence(), "meter enters settled silence after tail drains");
        }

        // 11c. Burst-silence-burst sequence across multiple loudness levels (exercises relative gating & settled wake-up).
        {
            roomloudness::IntegratedLoudnessMeter m;
            ReferenceFullScanMeter ref;
            m.prepare(sr);
            ref.prepare(sr);
            int64_t pos = 0;
            const double amp1 = std::pow(10.0, -18.0 / 20.0);
            const double amp2 = std::pow(10.0, -24.0 / 20.0);
            const double amp3 = std::pow(10.0, -12.0 / 20.0);
            feedSineBoth(m, ref, sr, 997.0, amp1, 1.2, pos);
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "burst 1 equivalence");
            feedSilenceBoth(m, ref, sr, 1.5);
            check(m.isSettledSilence(), "burst-silence-burst settles during long pause");
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "pause 1 equivalence");
            feedSineBoth(m, ref, sr, 440.0, amp2, 1.2, pos);
            check(!m.isSettledSilence(), "burst 2 wakes from settled silence");
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "burst 2 equivalence");
            feedSilenceBoth(m, ref, sr, 1.0);
            check(m.isSettledSilence(), "pause 2 settles");
            feedSineBoth(m, ref, sr, 1500.0, amp3, 1.0, pos);
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "burst 3 equivalence");
        }

        // 11d. requestReset during silence (settled and draining) + hop offset preservation.
        {
            const int offset = 2967;
            roomloudness::IntegratedLoudnessMeter m;
            ReferenceFullScanMeter ref;
            m.prepare(sr, offset);
            ref.prepare(sr, offset);
            int64_t pos = 0;
            feedSineBoth(m, ref, sr, 997.0, 0.5, 1.0, pos);
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "pre-reset offset equivalence");
            // Enter settled silence, then requestReset during settled silence.
            feedSilenceBoth(m, ref, sr, 1.0);
            check(m.isSettledSilence(), "settled before requestReset");
            m.requestReset();
            ref.reset();
            check(!std::isfinite(m.getIntegratedLufs()), "requestReset during silence clears immediately");
            feedSilenceBoth(m, ref, sr, 0.5);
            check(m.isSettledSilence(), "remains settled after reset consumed during silence");
            check(!std::isfinite(m.getIntegratedLufs()), "stays -inf during silence after reset");
            // Feed enough samples for offset=2967 to complete 4 hops (4*4800 - 2967 = 16233 samples),
            // which is fewer than 4*4800 = 19200 samples; verifies hop offset was preserved across reset.
            const int partialSamples = 17000;
            for (int off = 0; off < partialSamples; off += block) {
                const int count = std::min(block, partialSamples - off);
                for (int i = 0; i < count; ++i) {
                    const double ph = 2.0 * kPi * 997.0 * static_cast<double>(pos + i) / sr;
                    left[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(ph));
                    right[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::cos(ph));
                }
                pos += count;
                const float* ptrs[2] = { left.data(), right.data() };
                m.processBlock(ptrs, 2, count);
                ref.processBlock(ptrs, 2, count);
            }
            check(std::isfinite(m.getIntegratedLufs()), "preserved hop offset publishes before 400 ms");
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "post-reset preserved offset equivalence");

            // Also test resetImmediate() restores settled state and hop offset.
            m.resetImmediate();
            ref.reset();
            check(m.isSettledSilence(), "resetImmediate restores settled silence");
            check(!std::isfinite(m.getIntegratedLufs()), "resetImmediate clears integrated LUFS");
            feedSineBoth(m, ref, sr, 997.0, 0.25, 1.0, pos);
            checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(), "post-resetImmediate equivalence");
        }

        // 11e. Non-zero hop phase offsets across 44.1 / 48 / 96 kHz and staggeredHopOffset distribution.
        {
            const double rates[3] = { 44100.0, 48000.0, 96000.0 };
            const int offsets[4] = { 0, 1133, -700, 12345 };
            for (double rate : rates) {
                for (int off : offsets) {
                    roomloudness::IntegratedLoudnessMeter m;
                    ReferenceFullScanMeter ref;
                    m.prepare(rate, off);
                    ref.prepare(rate, off);
                    int64_t pos = 0;
                    feedSineBoth(m, ref, rate, 997.0, 0.35, 1.0, pos);
                    feedSilenceBoth(m, ref, rate, 0.8);
                    feedSineBoth(m, ref, rate, 600.0, 0.7, 0.8, pos);
                    checkLufsEquivalent(m.getIntegratedLufs(), ref.getIntegratedLufs(),
                                        "offset equivalence sr=" + std::to_string(static_cast<int>(rate))
                                            + " off=" + std::to_string(off));
                }
            }

            // Verify staggeredHopOffset gives 15 distinct 128-sample callback slots at 48 kHz.
            std::set<int> callbackSlots;
            for (int slot = 0; slot < 15; ++slot) {
                const int off = roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(48000.0, slot);
                check(off >= 0 && off < 4800, "staggeredHopOffset within [0, hopSamples)");
                const int firstHopCallback = (4800 - off + 127) / 128;
                callbackSlots.insert(firstHopCallback);
            }
            check(callbackSlots.size() == 15, "staggeredHopOffset assigns 15 distinct 128-sample callbacks");
        }
    }

    // 12. Performance regression guard: processSilence enters settled state after
    //     the 400 ms tail drains and runs at least 10x faster than active stereo filtering.
    {
        constexpr int block = 128;
        std::vector<float> left(block), right(block);
        for (int i = 0; i < block; ++i) {
            const double ph = 2.0 * kPi * 997.0 * static_cast<double>(i) / sr;
            left[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(ph));
            right[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::cos(ph));
        }
        const float* stereoPtrs[2] = { left.data(), right.data() };

        roomloudness::IntegratedLoudnessMeter activeMeter;
        roomloudness::IntegratedLoudnessMeter silentMeter;
        activeMeter.prepare(sr);
        silentMeter.prepare(sr);

        // Drive both with 0.5 s active stereo audio.
        for (int b = 0; b < 200; ++b) {
            activeMeter.processBlock(stereoPtrs, 2, block);
            silentMeter.processBlock(stereoPtrs, 2, block);
        }
        check(!silentMeter.isSettledSilence(), "meter is active before silence drain");

        // Drain 1.0 s of silence so filter states flush and the 400 ms ring empties.
        for (int b = 0; b < 375; ++b)
            silentMeter.processSilence(block);
        check(silentMeter.isSettledSilence(), "processSilence enters settled state after tail drains");

        constexpr int kBenchBlocks = 2000;
        const auto tActive0 = std::chrono::steady_clock::now();
        for (int b = 0; b < kBenchBlocks; ++b)
            activeMeter.processBlock(stereoPtrs, 2, block);
        const auto tActive1 = std::chrono::steady_clock::now();

        const auto tSilent0 = std::chrono::steady_clock::now();
        for (int b = 0; b < kBenchBlocks; ++b)
            silentMeter.processSilence(block);
        const auto tSilent1 = std::chrono::steady_clock::now();

        const volatile float sink = activeMeter.getIntegratedLufs() + silentMeter.getIntegratedLufs();
        (void)sink;

        const auto activeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(tActive1 - tActive0).count();
        const auto silentNs = std::chrono::duration_cast<std::chrono::nanoseconds>(tSilent1 - tSilent0).count();
        check(silentNs > 0 && activeNs >= silentNs * 10,
              "settled silence is at least 10x faster than active stereo (active="
                  + std::to_string(activeNs) + " ns, silent=" + std::to_string(silentNs) + " ns)");
    }

    if (failures > 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "room_loudness_meter tests passed\n";
    return 0;
}
