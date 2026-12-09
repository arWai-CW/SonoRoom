#include "../Source/SonobusPluginProcessor.h"
#include <iostream>
#include <random>

namespace {
void runBlock(SonobusAudioProcessor& processor, juce::AudioBuffer<float>& audio,
              juce::MidiBuffer& midi) [[clang::nonblocking]]
{
    processor.processBlock(audio, midi);
}

bool makePlaybackFile(const juce::File& file)
{
    juce::WavAudioFormat format;
    auto stream = file.createOutputStream();
    if (!stream)
        return false;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        format.createWriterFor(stream.get(), 48000.0, 8, 16, {}, 0));
    if (!writer)
        return false;
    stream.release();
    juce::AudioBuffer<float> samples(8, 65536);
    for (int channel = 0; channel < samples.getNumChannels(); ++channel)
        for (int sample = 0; sample < samples.getNumSamples(); ++sample)
            samples.setSample(channel, sample, sample % 2 == 0 ? 0.25f : -0.25f);
    return writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples());
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    const juce::TemporaryFile playbackFile(".wav");
    auto ownedProcessor = std::make_unique<SonobusAudioProcessor>();
    auto& processor = *ownedProcessor;
    processor.setRateAndBufferSizeDetails(48000.0, 128);
    processor.prepareToPlay(48000.0, 128);
    if (!makePlaybackFile(playbackFile.getFile()))
        return 1;

    const int channels = juce::jmax(processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels());
    juce::AudioBuffer<float> audio(channels, 8192);
    juce::MidiBuffer midi;
    const auto run = [&](int samples, float inputLevel = 0.0f) {
        audio.setSize(channels, samples, false, false, true);
        audio.clear();
        for (int channel = 0; channel < processor.getMainBusNumInputChannels(); ++channel)
            for (int sample = 0; sample < samples; ++sample)
                audio.setSample(channel, sample, inputLevel);
        runBlock(processor, audio, midi);
    };
    SonoAudio::DelayParams delay;
    delay.enabled = true;
    delay.delayTimeMs = 1.0f;
    processor.setInputMonitorDelayParams(0, delay);
    processor.insertInputChannelGroup(0, 0, 1);
    processor.setInputGroupCount(2);
    processor.moveInputChannelGroupTo(1, 0);
    if (!processor.connectRemotePeer("127.0.0.1", processor.getUdpLocalPort(), "RT test", "", false)
        || processor.getNumberRemotePeers() != 1) {
        std::cerr << "Could not create the local test peer\n";
        return 1;
    }
    run(128);
    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) != 0.0f) {
        std::cerr << "Oversized callback did not clear the unprocessed output tail\n";
        return 1;
    }

    if (!processor.loadURLIntoTransport(juce::URL(playbackFile.getFile())))
        return 1;
    processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramSendChannels)->setValueNotifyingHost(0.0f);
    processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramSendFileAudio)->setValueNotifyingHost(1.0f);
    processor.getTransportSource().start();
    run(8192);

    juce::Timer::callAfterDelay(250, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    juce::MessageManager::getInstance()->runDispatchLoop();
    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) == 0.0f || processor.getActiveSendChannelCount() < 8
        || processor.getFilePlaybackMeterSource().getNumChannels() != 8) {
        std::cerr << "Deferred preparation did not recover the oversized block and 8-channel send\n";
        return 1;
    }

    std::mt19937 random(714);
    std::uniform_int_distribution<int> blockSize(64, 8192);
    for (int i = 0; i < 10000; ++i)
        run(blockSize(random));

    processor.releaseResources();
}
