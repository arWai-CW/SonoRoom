#include "../Source/RoomInputDynamics.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace
{
void require(bool condition, const char* msg)
{
    if (!condition) {
        std::cerr << "FAIL: " << msg << "\n";
        std::exit(1);
    }
}

void fillSine(juce::AudioBuffer<float>& buf, double sampleRate, double freqHz, float amplitude, double& phase)
{
    const double inc = 2.0 * juce::MathConstants<double>::pi * freqHz / sampleRate;
    for (int s = 0; s < buf.getNumSamples(); ++s) {
        const float val = amplitude * static_cast<float>(std::sin(phase));
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            buf.setSample(ch, s, val);
        phase += inc;
    }
}

float rmsOf(const juce::AudioBuffer<float>& buf, int ch)
{
    double sum = 0.0;
    const float* p = buf.getReadPointer(ch);
    for (int i = 0; i < buf.getNumSamples(); ++i)
        sum += static_cast<double>(p[i]) * static_cast<double>(p[i]);
    return static_cast<float>(std::sqrt(sum / std::max(1, buf.getNumSamples())));
}
} // namespace

int main()
{
    using namespace roominput;

    // 1. Zero lookahead latency guarantee
    static_assert(InputDynamicsProcessor::getLatencySamples() == 0, "Input dynamics must have 0 samples latency");

    // 2. Parameter clamping and presets
    {
        InputDynamicsParams bad;
        bad.gateThresholdDb = std::numeric_limits<float>::quiet_NaN();
        bad.gateRatio = 0.1f;
        bad.compRatio = 50.0f;
        bad.compMakeupDb = -5.0f;
        const auto c = InputDynamicsParams::clamped(bad);
        require(c.gateThresholdDb >= -80.0f && c.gateThresholdDb <= 0.0f, "gateThresholdDb clamped");
        require(c.gateRatio == 1.0f, "gateRatio clamped to min");
        require(c.compRatio == 20.0f, "compRatio clamped to max");
        require(c.compMakeupDb == 0.0f, "compMakeupDb clamped to min");

        const auto vocal = InputDynamicsParams::forPreset(InputDynamicsPreset::Vocal);
        require(vocal.gateEnabled && vocal.compEnabled, "Vocal preset enables gate and comp");
        const auto inst = InputDynamicsParams::forPreset(InputDynamicsPreset::Instrument);
        require(inst.gateEnabled && inst.compEnabled, "Instrument preset enables gate and comp");
        require(inst != vocal, "Instrument preset differs from Vocal preset");
        const auto bypass = InputDynamicsParams::forPreset(InputDynamicsPreset::Bypass);
        require(!bypass.gateEnabled && !bypass.compEnabled, "Bypass preset disables gate and comp");
    }

    // 3. Noise gate attenuates low-level noise below threshold while passing loud signal
    {
        InputDynamicsProcessor dyn;
        constexpr double sr = 48000.0;
        constexpr int block = 256;
        dyn.prepare(sr, block, 2);

        InputDynamicsParams p;
        p.gateEnabled = true;
        p.gateThresholdDb = -25.0f;
        p.gateRatio = 10.0f;
        p.gateAttackMs = 2.0f;
        p.gateReleaseMs = 20.0f;
        p.compEnabled = false;
        dyn.setParams(p);

        juce::AudioBuffer<float> buf(2, block);
        double phase = 0.0;

        // Low-level noise (-45 dB ~ 0.0056) should be strongly attenuated after settling
        const float quietAmp = juce::Decibels::decibelsToGain(-45.0f);
        for (int b = 0; b < 40; ++b) {
            fillSine(buf, sr, 440.0, quietAmp, phase);
            dyn.processBlock(buf, 2, block);
        }
        const float quietInRms = quietAmp * 0.7071f;
        const float quietOutRms = rmsOf(buf, 0);
        require(quietOutRms < quietInRms * 0.25f, "Noise gate attenuates signal below threshold");
        require(dyn.getGainReductionDb() > 3.0f, "Noise gate reports gain reduction");

        // Loud signal (-6 dB ~ 0.5) should pass cleanly above threshold
        const float loudAmp = juce::Decibels::decibelsToGain(-6.0f);
        for (int b = 0; b < 40; ++b) {
            fillSine(buf, sr, 440.0, loudAmp, phase);
            dyn.processBlock(buf, 2, block);
        }
        const float loudInRms = loudAmp * 0.7071f;
        const float loudOutRms = rmsOf(buf, 0);
        require(std::abs(loudOutRms - loudInRms) < loudInRms * 0.1f, "Noise gate passes signal above threshold");
    }

    // 4. Compressor reduces peaks above threshold and reports positive GR
    {
        InputDynamicsProcessor dyn;
        constexpr double sr = 48000.0;
        constexpr int block = 256;
        dyn.prepare(sr, block, 2);

        InputDynamicsParams p;
        p.gateEnabled = false;
        p.compEnabled = true;
        p.compThresholdDb = -20.0f;
        p.compRatio = 4.0f;
        p.compAttackMs = 2.0f;
        p.compReleaseMs = 50.0f;
        p.compMakeupDb = 0.0f;
        dyn.setParams(p);

        juce::AudioBuffer<float> buf(2, block);
        double phase = 0.0;
        const float hotAmp = juce::Decibels::decibelsToGain(-4.0f);
        for (int b = 0; b < 40; ++b) {
            fillSine(buf, sr, 440.0, hotAmp, phase);
            dyn.processBlock(buf, 2, block);
        }
        const float inRms = hotAmp * 0.7071f;
        const float outRms = rmsOf(buf, 0);
        require(outRms < inRms * 0.6f, "Compressor reduces loud peaks");
        require(dyn.getGainReductionDb() > 4.0f, "Compressor reports gain reduction");
    }

    // 5. Click-free enable/bypass transition (no large sample-to-sample step jump)
    {
        InputDynamicsProcessor dyn;
        constexpr double sr = 48000.0;
        constexpr int block = 256;
        dyn.prepare(sr, block, 1);

        InputDynamicsParams p;
        p.compEnabled = false;
        p.compThresholdDb = -30.0f;
        p.compRatio = 8.0f;
        p.compAttackMs = 1.0f;
        p.compReleaseMs = 50.0f;
        dyn.setParams(p);

        juce::AudioBuffer<float> buf(1, block);
        buf.clear();
        for (int s = 0; s < block; ++s)
            buf.setSample(0, s, 0.5f);
        dyn.processBlock(buf, 1, block);
        const float lastBypassSample = buf.getSample(0, block - 1);
        require(std::abs(lastBypassSample - 0.5f) < 1e-5f, "Bypassed signal is unchanged");

        // Engage compressor mid-stream: first sample of transition block must start seamlessly at dry value
        p.compEnabled = true;
        dyn.setParams(p);
        for (int s = 0; s < block; ++s)
            buf.setSample(0, s, 0.5f);
        dyn.processBlock(buf, 1, block);
        const float firstActiveSample = buf.getSample(0, 0);
        require(std::abs(firstActiveSample - lastBypassSample) < 0.01f, "Enable transition is click-free");

        // Now bypass again: first sample must match compressed level seamlessly
        const float lastCompressedSample = buf.getSample(0, block - 1);
        p.compEnabled = false;
        dyn.setParams(p);
        for (int s = 0; s < block; ++s)
            buf.setSample(0, s, 0.5f);
        dyn.processBlock(buf, 1, block);
        const float firstBypassSample = buf.getSample(0, 0);
        require(std::abs(firstBypassSample - lastCompressedSample) < 0.05f, "Bypass transition is click-free");
    }

    // 6. Oversized block chunking (no crash, no allocation, finite output)
    {
        InputDynamicsProcessor dyn;
        dyn.prepare(48000.0, 128, 2);
        dyn.setParams(InputDynamicsParams::forPreset(InputDynamicsPreset::Vocal));
        juce::AudioBuffer<float> bigBuf(2, 1024);
        double phase = 0.0;
        fillSine(bigBuf, 48000.0, 300.0, 0.6f, phase);
        dyn.processBlock(bigBuf, 2, 1024);
        for (int ch = 0; ch < 2; ++ch)
            for (int s = 0; s < 1024; ++s)
                require(std::isfinite(bigBuf.getSample(ch, s)), "Oversized chunked output is finite");
    }

    std::cout << "Built-in JUCE DSP input dynamics passes gate, compressor, crossfade, preset, and chunking tests.\n";
}
