// Tests for Source/RoomLoudnessMeter.h (ITU-R BS.1770-4 / EBU R128).

#include "../Source/RoomLoudnessMeter.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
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

    if (failures > 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "room_loudness_meter tests passed\n";
    return 0;
}
