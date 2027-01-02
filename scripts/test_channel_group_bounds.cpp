#include "../Source/ChannelGroup.h"
#include <climits>
#include <cmath>
#include <iostream>
#include <memory>

namespace
{
bool check(bool condition, const char* label)
{
    if (!condition)
        std::cerr << "FAIL: " << label << '\n';
    return condition;
}

juce::ValueTree roundTripBinary(const juce::ValueTree& src)
{
    juce::MemoryBlock data;
    {
        juce::MemoryOutputStream stream(data, false);
        src.writeToStream(stream);
    }
    return juce::ValueTree::readFromData(data.getData(), data.getSize());
}

void fillBuffer(juce::AudioBuffer<float>& buf, float value)
{
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        float* ptr = buf.getWritePointer(ch);
        for (int s = 0; s < buf.getNumSamples(); ++s)
            ptr[s] = value;
    }
}

bool bufferIsSilent(const juce::AudioBuffer<float>& buf)
{
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        const float* ptr = buf.getReadPointer(ch);
        for (int s = 0; s < buf.getNumSamples(); ++s) {
            if (std::fabs(ptr[s]) > 1e-6f)
                return false;
        }
    }
    return true;
}
} // namespace

int main()
{
    bool ok = true;

    // 1. setFromChannelLayoutValueTree: negative chanstart
    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", -4, nullptr);
        layout.setProperty("numchan", 1, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(cg->params.chanStartIndex == 0, "negative chanstart clamped to 0");
        ok &= check(cg->params.numChannels == 1, "valid numchan preserved when chanstart clamped");

        juce::AudioBuffer<float> workBuffer(2, 16);
        fillBuffer(workBuffer, 0.5f);
        cg->processBlock(workBuffer, workBuffer, cg->params.chanStartIndex, cg->params.numChannels, 16, 1.0f);
    }

    // 2. setFromChannelLayoutValueTree: oversized numchan (> MAX_CHANNELS)
    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", 0, nullptr);
        layout.setProperty("numchan", 512, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(cg->params.chanStartIndex == 0, "chanstart=0 preserved");
        ok &= check(cg->params.numChannels == MAX_CHANNELS, "numchan=512 clamped to MAX_CHANNELS");

        juce::AudioBuffer<float> workBuffer(2, 16);
        juce::AudioBuffer<float> outBuffer(2, 16);
        fillBuffer(workBuffer, 0.25f);
        outBuffer.clear();
        cg->processPan(workBuffer, cg->params.chanStartIndex, outBuffer, 0, 2, 16, 1.0f);
    }

    // 3. setFromChannelLayoutValueTree: INT_MAX signed overflow & boundary clamping
    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", INT_MAX, nullptr);
        layout.setProperty("numchan", 2, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(cg->params.chanStartIndex == MAX_CHANNELS - 1, "INT_MAX chanstart clamped to MAX_CHANNELS - 1");
        ok &= check(cg->params.numChannels == 1, "numchan clamped to MAX_CHANNELS - chanStartIndex");
    }

    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", 60, nullptr);
        layout.setProperty("numchan", 10, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(cg->params.chanStartIndex == 60, "chanstart=60 preserved");
        ok &= check(cg->params.numChannels == MAX_CHANNELS - 60, "numchan clamped to remaining channels");
    }

    // 4. setFromChannelLayoutValueTree: negative / zero numchan & INT_MIN
    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", INT_MIN, nullptr);
        layout.setProperty("numchan", INT_MIN, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(cg->params.chanStartIndex == 0, "INT_MIN chanstart clamped to 0");
        ok &= check(cg->params.numChannels == 0, "INT_MIN numchan clamped to 0");
    }

    // 5. setFromChannelLayoutValueTree: > MAX_CHANNELS StereoPanners children
    {
        juce::ValueTree layout("Layout");
        layout.setProperty("chanstart", 0, nullptr);
        layout.setProperty("numchan", 4, nullptr);
        juce::ValueTree panList("StereoPanners");
        for (int i = 0; i < MAX_CHANNELS + 136; ++i) {
            juce::ValueTree p("Panner");
            p.setProperty("pan", (float)i * 0.01f, nullptr);
            panList.appendChild(p, nullptr);
        }
        layout.appendChild(panList, nullptr);
        const juce::ValueTree parsed = roundTripBinary(layout);

        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->params.setFromChannelLayoutValueTree(parsed);
        ok &= check(std::fabs(cg->params.pan[0] - 0.0f) < 1e-5f, "pan[0] parsed");
        ok &= check(std::fabs(cg->params.pan[MAX_CHANNELS - 1] - (float)(MAX_CHANNELS - 1) * 0.01f) < 1e-4f,
                    "pan[MAX_CHANNELS-1] parsed without OOB");
    }

    // 6. setFromValueTree: clamps all 6 channel index/count fields
    {
        juce::ValueTree tree("ChannelGroup");
        tree.setProperty("chanstart", -10, nullptr);
        tree.setProperty("numchan", 999, nullptr);
        tree.setProperty("pandeststart", -3, nullptr);
        tree.setProperty("pandestchans", 500, nullptr);
        tree.setProperty("mondeststart", 62, nullptr);
        tree.setProperty("mondestchans", 20, nullptr);
        const juce::ValueTree parsed = roundTripBinary(tree);

        SonoAudio::ChannelGroupParams params;
        params.setFromValueTree(parsed);
        ok &= check(params.chanStartIndex == 0, "setFromValueTree chanStartIndex clamped to 0");
        ok &= check(params.numChannels == MAX_CHANNELS, "setFromValueTree numChannels clamped to MAX_CHANNELS");
        ok &= check(params.panDestStartIndex == 0, "setFromValueTree panDestStartIndex clamped to 0");
        ok &= check(params.panDestChannels == MAX_CHANNELS, "setFromValueTree panDestChannels clamped to MAX_CHANNELS");
        ok &= check(params.monDestStartIndex == 62, "setFromValueTree monDestStartIndex preserved");
        ok &= check(params.monDestChannels == MAX_CHANNELS - 62,
                    "setFromValueTree monDestChannels clamped to MAX_CHANNELS - monDestStartIndex");
    }

    // 7. Defensive audio-loop tests bypassing deserialization (raw out-of-bounds params)
    {
        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->init(48000.0);

        juce::AudioBuffer<float> inBuf(2, 16);
        juce::AudioBuffer<float> outBuf(2, 16);
        fillBuffer(inBuf, 0.5f);
        outBuf.clear();

        // Negative chanStartIndex in processBlock (in-place and out-of-place)
        cg->params.chanStartIndex = -4;
        cg->params.numChannels = 1;
        cg->processBlock(inBuf, inBuf, -4, 1, 16, 1.0f);
        cg->processBlock(inBuf, outBuf, 0, 2, 16, 1.0f);
        ok &= check(bufferIsSilent(outBuf), "processBlock skips negative chanStartIndex");

        // INT_MAX overflow in processBlock
        cg->params.chanStartIndex = INT_MAX;
        cg->params.numChannels = 2;
        cg->processBlock(inBuf, inBuf, INT_MAX, 2, 16, 1.0f);
        cg->processBlock(inBuf, outBuf, 0, 2, 16, 1.0f);
        cg->params.chanStartIndex = 0;
        cg->params.numChannels = 2;
        cg->processBlock(inBuf, outBuf, -2, 2, 16, 1.0f);
        cg->processBlock(inBuf, outBuf, INT_MAX, 2, 16, 1.0f);
        cg->processBlock(inBuf, outBuf, 0, -1, 16, 1.0f);
        ok &= check(bufferIsSilent(outBuf), "processBlock skips invalid dest ranges and INT_MAX");

        // Oversized numChannels=512 in processPan (must not overflow procstate.lastpan[64])
        cg->params.chanStartIndex = 0;
        cg->params.numChannels = 512;
        cg->processPan(inBuf, 0, outBuf, 0, 2, 16, 1.0f);
        cg->processPan(inBuf, -4, outBuf, 0, 2, 16, 1.0f);
        cg->processPan(inBuf, INT_MAX, outBuf, 0, 2, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, -2, 2, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, INT_MAX, 2, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, -1, 1, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, -1, 4, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, 0, 0, 16, 1.0f);
        cg->processPan(inBuf, 0, outBuf, 0, -3, 16, 1.0f);

        // Negative & zero numChannels in processPan
        cg->params.numChannels = -5;
        cg->processPan(inBuf, 0, outBuf, 0, 2, 16, 1.0f);
        cg->params.numChannels = 0;
        cg->processPan(inBuf, 0, outBuf, 0, 2, 16, 1.0f);

        // Oversized & negative params in processMonitor (including delay enabled/disabled)
        cg->params.numChannels = 512;
        cg->setMonitoringDelayEnabled(true, 512);
        cg->processMonitor(inBuf, 0, outBuf, 0, 2, 16, 1.0f);
        cg->processMonitor(inBuf, -4, outBuf, 0, 2, 16, 1.0f);
        cg->processMonitor(inBuf, INT_MAX, outBuf, 0, 2, 16, 1.0f);
        cg->processMonitor(inBuf, 0, outBuf, -2, 2, 16, 1.0f);
        cg->processMonitor(inBuf, 0, outBuf, INT_MAX, 1, 16, 1.0f);
        cg->processMonitor(inBuf, 0, outBuf, -1, 4, 16, 1.0f);
        cg->processMonitor(inBuf, 0, outBuf, 0, 0, 16, 1.0f);

        cg->setMonitoringDelayEnabled(true, -4);
        ok &= check(!cg->params.monitorDelayParams.enabled, "negative monitor delay chans disables delay");
        cg->setMonitoringDelayEnabled(true, 0);
        ok &= check(!cg->params.monitorDelayParams.enabled, "zero monitor delay chans disables delay");
    }

    // 8. Regression test: valid stereo processBlock, processPan, processMonitor produce expected signal
    {
        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->init(48000.0);
        cg->params.chanStartIndex = 0;
        cg->params.numChannels = 2;
        cg->params.gain = 0.5f;
        cg->params.panStereo[0] = -1.0f;
        cg->params.panStereo[1] = 1.0f;
        cg->mainProcState.lastlevel = 0.5f;
        cg->mainProcState.laststereopan[0] = -1.0f;
        cg->mainProcState.laststereopan[1] = 1.0f;
        cg->mainProcState.lastPanGainFactor = 1.0f;

        juce::AudioBuffer<float> inBuf(2, 16);
        fillBuffer(inBuf, 1.0f);
        cg->processBlock(inBuf, inBuf, 0, 2, 16, 1.0f);
        ok &= check(std::fabs(inBuf.getSample(0, 8) - 0.5f) < 1e-5f, "valid stereo processBlock L gain");
        ok &= check(std::fabs(inBuf.getSample(1, 8) - 0.5f) < 1e-5f, "valid stereo processBlock R gain");

        juce::AudioBuffer<float> outBuf(2, 16);
        outBuf.clear();
        cg->processPan(inBuf, 0, outBuf, 0, 2, 16, 1.0f);
        ok &= check(std::fabs(outBuf.getSample(0, 8) - 0.5f) < 1e-5f, "valid stereo processPan L output");
        ok &= check(std::fabs(outBuf.getSample(1, 8) - 0.5f) < 1e-5f, "valid stereo processPan R output");

        // Mono sum (destNumChans == 1)
        juce::AudioBuffer<float> monoOut(1, 16);
        monoOut.clear();
        cg->processPan(inBuf, 0, monoOut, 0, 1, 16, 1.0f);
        ok &= check(std::fabs(monoOut.getSample(0, 8) - 1.0f) < 1e-5f, "valid mono sum processPan output");

        // Monitor stereo output
        outBuf.clear();
        cg->monProcState.lastlevel = 1.0f;
        cg->monProcState.laststereopan[0] = -1.0f;
        cg->monProcState.laststereopan[1] = 1.0f;
        cg->processMonitor(inBuf, 0, outBuf, 0, 2, 16, 1.0f);
        ok &= check(std::fabs(outBuf.getSample(0, 8) - 0.5f) < 1e-5f, "valid stereo processMonitor L output");
        ok &= check(std::fabs(outBuf.getSample(1, 8) - 0.5f) < 1e-5f, "valid stereo processMonitor R output");
    }

    // 9. Regression test: zero-gain steady-state short-circuit in processBlock
    {
        auto cg = std::make_unique<SonoAudio::ChannelGroup>();
        cg->init(48000.0);
        cg->params.chanStartIndex = 0;
        cg->params.numChannels = 2;
        cg->params.gain = 0.0f;
        cg->mainProcState.lastlevel = 0.0f;

        juce::AudioBuffer<float> workBuffer(2, 16);
        fillBuffer(workBuffer, 0.75f);
        cg->processBlock(workBuffer, workBuffer, 0, 2, 16, 1.0f);
        ok &= check(bufferIsSilent(workBuffer), "zero-gain in-place processBlock clears stale samples");

        juce::AudioBuffer<float> inBuf(2, 16);
        fillBuffer(inBuf, 0.75f);
        juce::AudioBuffer<float> outBuf(2, 16);
        fillBuffer(outBuf, 0.25f);
        cg->mainProcState.lastlevel = 0.0f;
        cg->processBlock(inBuf, outBuf, 0, 2, 16, 1.0f);
        ok &= check(std::fabs(outBuf.getSample(0, 8) - 0.25f) < 1e-6f &&
                        std::fabs(outBuf.getSample(1, 8) - 0.25f) < 1e-6f,
                    "zero-gain out-of-place processBlock leaves destination untouched");
        ok &= check(std::fabs(inBuf.getSample(0, 8) - 0.75f) < 1e-6f,
                    "zero-gain out-of-place processBlock leaves source untouched");

        // Muted subgroup with nonzero params.gain: steady zero gain must still clear in-place.
        cg->params.gain = 0.8f;
        cg->params.muted = true;
        cg->mainProcState.lastlevel = 0.0f;
        fillBuffer(workBuffer, -0.6f);
        cg->processBlock(workBuffer, workBuffer, 0, 2, 16, 1.0f);
        ok &= check(bufferIsSilent(workBuffer), "muted subgroup zero-gain in-place path still clears");

        // A ramp from a nonzero lastlevel down to zero gain must keep its gradual ramp.
        cg->params.muted = false;
        cg->params.gain = 1.0f;
        cg->mainProcState.lastlevel = 1.0f;
        fillBuffer(workBuffer, 1.0f);
        cg->processBlock(workBuffer, workBuffer, 0, 2, 16, 0.0f);
        ok &= check(workBuffer.getSample(0, 0) > 0.5f && workBuffer.getSample(0, 15) < workBuffer.getSample(0, 0),
                    "non-steady ramp to zero gain still ramps instead of clearing abruptly");
    }

    if (!ok) {
        std::cerr << "channel_group_bounds_test FAILED\n";
        return 1;
    }

    std::cout << "channel_group_bounds_test PASSED\n";
    return 0;
}
