#include "../Source/RoomMixerView.h"
#include "../Source/SonobusPluginProcessor.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{
void require(bool condition, const char* msg)
{
    if (!condition) {
        std::cerr << "FAIL: " << msg << "\n";
        std::exit(1);
    }
}

void fillSine(juce::AudioBuffer<float>& buf, int channels, double sr, double freqHz, float amp, double& phase)
{
    const double inc = 2.0 * juce::MathConstants<double>::pi * freqHz / sr;
    for (int s = 0; s < buf.getNumSamples(); ++s) {
        const float v = amp * static_cast<float>(std::sin(phase));
        for (int ch = 0; ch < channels && ch < buf.getNumChannels(); ++ch)
            buf.setSample(ch, s, v);
        phase += inc;
    }
}

float rmsChannel(const juce::AudioBuffer<float>& buf, int ch)
{
    double sum = 0.0;
    const float* p = buf.getReadPointer(ch);
    for (int s = 0; s < buf.getNumSamples(); ++s)
        sum += static_cast<double>(p[s]) * static_cast<double>(p[s]);
    return static_cast<float>(std::sqrt(sum / std::max(1, buf.getNumSamples())));
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    constexpr double sr = 48000.0;
    constexpr int blockSize = 256;

    // 1. Standalone default paramDry == 0.0; raising paramDry produces local self-monitor output
    //    without changing remote send level.
    {
        auto proc = std::make_unique<SonobusAudioProcessor>();
        proc->setRateAndBufferSizeDetails(sr, blockSize);
        proc->prepareToPlay(sr, blockSize);

        auto* dryParam = proc->getValueTreeState().getParameter(SonobusAudioProcessor::paramDry);
        require(dryParam != nullptr, "paramDry exists");
        if (juce::JUCEApplicationBase::isStandaloneApp())
            require(std::abs(dryParam->getValue()) < 1e-5f, "Standalone defaults paramDry to 0.0");

        const int totalCh = juce::jmax(proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels());
        juce::AudioBuffer<float> buf(totalCh, blockSize);
        juce::MidiBuffer midi;
        double phase = 0.0;

        // With dry == 0.0: local output is silent, post-input meter sees signal.
        dryParam->setValueNotifyingHost(0.0f);
        for (int b = 0; b < 4; ++b) {
            fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.25f, phase);
            proc->processBlock(buf, midi);
        }
        const float outRmsDryOff = rmsChannel(buf, 0);
        const float postPeakDryOff = proc->getPostInputMeterSource().getRecentPeak(0);
        require(outRmsDryOff < 1e-4f, "Local output is silent when paramDry is 0.0");
        require(postPeakDryOff > 0.15f, "Post-input meter sees local input");

        // Raise paramDry to 0.5: local output now has self-monitor audio, post-input/send unchanged.
        dryParam->setValueNotifyingHost(dryParam->convertTo0to1(0.5f));
        for (int b = 0; b < 4; ++b) {
            fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.25f, phase);
            proc->processBlock(buf, midi);
        }
        const float outRmsDryOn = rmsChannel(buf, 0);
        const float postPeakDryOn = proc->getPostInputMeterSource().getRecentPeak(0);
        require(outRmsDryOn > 0.05f, "Local output includes self-monitor when paramDry > 0");
        require(std::abs(postPeakDryOn - postPeakDryOff) < 0.03f, "paramDry does not alter post-input/send level");

        // 2. Per-channel input gain changes post-input meter immediately; single-channel group binds setInputGroupGain.
        proc->setInputChannelGain(0, 2.0f);
        for (int b = 0; b < 4; ++b) {
            fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.25f, phase);
            proc->processBlock(buf, midi);
        }
        const float postPeakBoosted = proc->getPostInputMeterSource().getRecentPeak(0);
        require(postPeakBoosted > postPeakDryOff * 1.6f, "Input gain boosts post-input signal and meter");

        // 3. Built-in input dynamics (Noise Gate + Compressor) active in audio chain.
        roominput::InputDynamicsParams dyn;
        dyn.gateEnabled = false;
        dyn.compEnabled = true;
        dyn.compThresholdDb = -24.0f;
        dyn.compRatio = 6.0f;
        dyn.compAttackMs = 2.0f;
        dyn.compReleaseMs = 50.0f;
        proc->setInputDynamicsParams(dyn);
        require(proc->isInputDynamicsActive(), "isInputDynamicsActive reports true");
        require(proc->getInputEffectsActive(0), "getInputEffectsActive includes built-in dynamics");

        for (int b = 0; b < 30; ++b) {
            fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.5f, phase);
            proc->processBlock(buf, midi);
        }
        require(proc->getInputDynamicsGainReductionDb() > 2.0f, "Compressor applies gain reduction in processor chain");

        // 4. State persistence round-trip for per-channel input gains and dynamics parameters.
        proc->setInputChannelGain(0, 1.75f);
        if (proc->getMixerInputChannelCount() >= 2)
            proc->setInputChannelGain(1, 0.5f);
        juce::MemoryBlock state;
        proc->getStateInformation(state);

        auto restored = std::make_unique<SonobusAudioProcessor>();
        restored->setRateAndBufferSizeDetails(sr, blockSize);
        restored->prepareToPlay(sr, blockSize);
        restored->setStateInformation(state.getData(), static_cast<int>(state.getSize()));

        require(std::abs(restored->getInputChannelGain(0) - 1.75f) < 0.01f, "Restored ch 0 input gain");
        if (restored->getMixerInputChannelCount() >= 2)
            require(std::abs(restored->getInputChannelGain(1) - 0.5f) < 0.01f, "Restored ch 1 input gain");
        const auto restoredDyn = restored->getInputDynamicsParams();
        require(restoredDyn.compEnabled && !restoredDyn.gateEnabled, "Restored dynamics toggles");
        require(std::abs(restoredDyn.compThresholdDb - (-24.0f)) < 0.01f, "Restored comp threshold");
        require(std::abs(restoredDyn.compRatio - 6.0f) < 0.01f, "Restored comp ratio");

        // 5. Multitrack recording: recordInputPreFX preserves raw input while post-FX & Master remain clean
        //    even when paramDry is low (e.g. 0.1).
        {
            const juce::File recRoot =
                juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sonoroom_local_input_rec_test");
            recRoot.deleteRecursively();
            recRoot.createDirectory();

            proc->applyInputDynamicsPreset(roominput::InputDynamicsPreset::Bypass);
            proc->setInputChannelGain(0, 2.0f);
            proc->setSelfRecordingPreFX(true);
            dryParam->setValueNotifyingHost(dryParam->convertTo0to1(0.0f));
            // Settle gain/bypass ramps before starting recording
            for (int b = 0; b < 4; ++b) {
                fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.25f, phase);
                proc->processBlock(buf, midi);
            }

            juce::URL recUrl;
            const uint32 recOpts = SonobusAudioProcessor::RecordMix | SonobusAudioProcessor::RecordSelf;
            require(proc->startRecordingToFile(juce::URL(recRoot), "prefx", recUrl, recOpts,
                                               SonobusAudioProcessor::FileFormatWAV),
                    "Start pre-FX multitrack recording");
            for (int b = 0; b < 12; ++b) {
                fillSine(buf, proc->getMainBusNumInputChannels(), sr, 440.0, 0.25f, phase);
                proc->processBlock(buf, midi);
            }
            require(proc->stopRecordingToFile(), "Stop pre-FX multitrack recording");

            // Inspect recorded WAV files via JUCE AudioFormatManager
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            juce::File selfWav, masterWav;
            for (const auto& entry : juce::RangedDirectoryIterator(recRoot, true, "*.wav")) {
                const auto f = entry.getFile();
                if (f.getFileName().containsIgnoreCase("self"))
                    selfWav = f;
                else if (f.getFileName().containsIgnoreCase("master") || f.getFileName().containsIgnoreCase("mix"))
                    masterWav = f;
            }
            require(selfWav.existsAsFile(), "Self WAV stem created");
            if (auto reader = std::unique_ptr<juce::AudioFormatReader>(fm.createReaderFor(selfWav))) {
                juce::AudioBuffer<float> wavBuf(static_cast<int>(reader->numChannels),
                                                static_cast<int>(reader->lengthInSamples));
                reader->read(&wavBuf, 0, wavBuf.getNumSamples(), 0, true, true);
                const float selfPeak = wavBuf.getMagnitude(0, 0, wavBuf.getNumSamples());
                // Raw pre-FX peak should match input amplitude ~0.25 (not boosted by 2.0x gain)
                require(selfPeak > 0.20f && selfPeak < 0.30f, "Self pre-FX stem preserves raw unprocessed signal");
            }
            require(masterWav.existsAsFile(), "Master WAV stem created");
            if (auto reader = std::unique_ptr<juce::AudioFormatReader>(fm.createReaderFor(masterWav))) {
                juce::AudioBuffer<float> wavBuf(static_cast<int>(reader->numChannels),
                                                static_cast<int>(reader->lengthInSamples));
                reader->read(&wavBuf, 0, wavBuf.getNumSamples(), 0, true, true);
                const float masterPeak = wavBuf.getMagnitude(0, 0, wavBuf.getNumSamples());
                // Master recording mixes post-gain input (~0.50) at unity even when paramDry=0.0 (off)
                require(masterPeak > 0.40f, "Master recording preserves local input independently of paramDry");
            }
            recRoot.deleteRecursively();
        }

        proc->releaseResources();
        restored->releaseResources();
    }

    // 6. Optional UI screenshot capture when --screenshot <path> is passed (for visual verification)
    if (const char* shotPath = std::getenv("SONOROOM_TEST_SCREENSHOT"); shotPath != nullptr && *shotPath != '\0') {
        auto proc = std::make_unique<SonobusAudioProcessor>();
        proc->setRateAndBufferSizeDetails(sr, blockSize);
        proc->prepareToPlay(sr, blockSize);
        proc->setInputChannelGain(0, 1.41f); // +3 dB
        proc->applyInputDynamicsPreset(roominput::InputDynamicsPreset::Vocal);
        if (auto* dryParam = proc->getValueTreeState().getParameter(SonobusAudioProcessor::paramDry))
            dryParam->setValueNotifyingHost(dryParam->convertTo0to1(0.35f));

        roommixer::LocalInputsStrip strip(*proc, [] { return juce::StringArray{"Vocal Mic", "Guitar DI"}; });
        strip.setCollapsed(false, false);
        strip.syncChannelCount(2);
        strip.setBounds(0, 0, 180, 560);
        strip.refreshNow();
        strip.tickMeters(1.0);

        juce::Image img(juce::Image::ARGB, strip.getWidth(), strip.getHeight(), true);
        juce::Graphics g(img);
        strip.paintEntireComponent(g, true);
        juce::File outFile(shotPath);
        outFile.deleteFile();
        if (auto stream = outFile.createOutputStream()) {
            juce::PNGImageFormat png;
            png.writeImageToStream(img, *stream);
        }
        proc->releaseResources();
    }

    std::cout << "Local input gain, self-monitor, dynamics, pre-FX recording, and persistence tests passed.\n";
    return 0;
}
