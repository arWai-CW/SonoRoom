#include "../Source/SonobusPluginProcessor.h"
#include "aoo/aoo_pcm.h"
#include <array>
#include <iostream>
#include <random>

namespace {
bool receivesPastConfiguredBlock()
{
    constexpr int blockSize = 128;
    constexpr int sampleRate = 48000;
    aoo::isource::pointer source(aoo::isource::create(1));
    aoo::isink::pointer sink(aoo::isink::create(2));
    struct Endpoint {
        aoo::isource& source;
        aoo::isink& sink;
    } endpoint{*source, *sink};
    const auto toSource = +[](void* user, const char* packet, int32_t bytes) {
        auto& peer = *static_cast<Endpoint*>(user);
        return peer.source.handle_message(packet, bytes, user, nullptr);
    };
    const auto toSink = +[](void* user, const char* packet, int32_t bytes) {
        auto& peer = *static_cast<Endpoint*>(user);
        return peer.sink.handle_message(packet, bytes, user, nullptr);
    };
    aoo_format_pcm format{{AOO_CODEC_PCM, 1, sampleRate, blockSize}, AOO_PCM_FLOAT32};
    source->setup(sampleRate, blockSize, 1);
    source->set_format(format.header);
    source->add_sink(&endpoint, 2, toSink);
    sink->setup(sampleRate, blockSize, 1);
    sink->set_buffersize(10);
    sink->invite_source(&endpoint, 1, toSource);
    source->start();

    std::array<aoo_sample, blockSize> audio;
    audio.fill(0.25);
    const aoo_sample* input[] {audio.data()};
    std::array<aoo_sample, 2 * blockSize + 1> received{};
    aoo_sample* output[] {received.data()};
    const auto start = aoo_osctime_get();
    const auto tick = aoo_osctime_fromseconds(double(blockSize) / sampleRate);
    for (int block = 0; block < 32; ++block) {
        source->process(input, blockSize, start + block * tick);
        source->send();
        if (block % 3 == 2) {
            received.fill(0);
            if (sink->process(output, static_cast<int>(received.size()), start + block * tick)
                && received[blockSize] > 0.1 && received.back() > 0.1)
                return true;
        }
    }
    return false;
}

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

#if JUCE_MAC
namespace juce { extern void initialiseNSApplication(); }
#endif

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
#if JUCE_MAC
    juce::initialiseNSApplication();
#endif
    const juce::TemporaryFile playbackFile(".wav");
    auto ownedProcessor = std::make_unique<SonobusAudioProcessor>();
    auto& processor = *ownedProcessor;
    if (!receivesPastConfiguredBlock()) {
        std::cerr << "AOO did not fill samples after its configured receive block\n";
        return 1;
    }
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
    auto* sendChannels = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramSendChannels);
    auto* sendFile = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramSendFileAudio);
    sendChannels->setValueNotifyingHost(0.5f);
    sendFile->setValueNotifyingHost(0.0f);
    run(128, 0.25f);
    run(128, 0.25f);
    const float monoPeakBeforeGrowth = processor.getSendMeterSource().getMaxOverallLevel(0);

    {
        const juce::File recRoot =
            juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sonoroom_rt_rec_test");
        recRoot.deleteRecursively();
        recRoot.createDirectory();
        juce::URL recUrl;
        const uint32 recOpts = SonobusAudioProcessor::RecordMix | SonobusAudioProcessor::RecordSelf |
                               SonobusAudioProcessor::RecordIndividualUsers | SonobusAudioProcessor::RecordSharedAux1 |
                               SonobusAudioProcessor::RecordSharedAux2;
        if (!processor.startRecordingToFile(juce::URL(recRoot), "take", recUrl, recOpts,
                                            SonobusAudioProcessor::FileFormatWAV) ||
            !processor.isRecordingToFile()) {
            std::cerr << "Failed to start RT multitrack recording\n";
            recRoot.deleteRecursively();
            return 1;
        }
        run(128, 0.25f);
        run(256, 0.1f);
        if (!processor.stopRecordingToFile() || processor.isRecordingToFile()) {
            std::cerr << "Failed to stop RT multitrack recording\n";
            recRoot.deleteRecursively();
            return 1;
        }
        recRoot.deleteRecursively();
    }

    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) != 0.0f) {
        std::cerr << "Oversized callback did not clear the unprocessed output tail\n";
        return 1;
    }

    if (!processor.loadURLIntoTransport(juce::URL(playbackFile.getFile())))
        return 1;
    sendChannels->setValueNotifyingHost(0.0f);
    sendFile->setValueNotifyingHost(1.0f);
    processor.getTransportSource().start();
    run(8192);

    juce::Timer::callAfterDelay(250, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    juce::MessageManager::getInstance()->runDispatchLoop();
    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) == 0.0f || processor.getActiveSendChannelCount() < 8
        || processor.getFilePlaybackMeterSource().getNumChannels() != 8) {
        std::cerr << "Deferred preparation did not recover the oversized block and 8-channel send"
                  << " (mag=" << audio.getMagnitude(4096, 4096)
                  << " activeSend=" << processor.getActiveSendChannelCount()
                  << " fileMeterChans=" << processor.getFilePlaybackMeterSource().getNumChannels()
                  << ")\n";
        return 1;
    }

    // AOO's known lock suppressions require symbolizing each receive chunk.
    // The peer paths are covered above; keep the larger stress loop bounded.
    processor.removeRemotePeer(0);
    if (processor.getNumberRemotePeers() != 0)
        return 1;

    std::mt19937 random(714);
    std::uniform_int_distribution<int> blockSize(64, 8192);
    for (int i = 0; i < 10000; ++i)
        run(blockSize(random));

    sendChannels->setValueNotifyingHost(0.5f);
    sendFile->setValueNotifyingHost(0.0f);
    run(128, 0.25f); // settle one-block pan gain ramp after inputPostBuffer grew
    processor.getSendMeterSource().clearMaxNum(0);
    run(128, 0.25f);
    const float monoPeakAfterGrowth = processor.getSendMeterSource().getMaxOverallLevel(0);
    if (monoPeakBeforeGrowth <= 0.0f
        || std::abs(monoPeakAfterGrowth - monoPeakBeforeGrowth) > 0.0001f) {
        std::cerr << "Mono send gain changed after growing scratch capacity"
                  << " (before=" << monoPeakBeforeGrowth
                  << " after=" << monoPeakAfterGrowth << ")\n";
        return 1;
    }

    processor.releaseResources();
}
