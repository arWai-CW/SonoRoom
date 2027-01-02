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
}

#if JUCE_MAC
namespace juce
{
extern void initialiseNSApplication();
}
#endif

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
#if JUCE_MAC
    juce::initialiseNSApplication();
#endif
    auto ownedProcessor = std::make_unique<SonobusAudioProcessor>();
    auto& processor = *ownedProcessor;
    if (!receivesPastConfiguredBlock()) {
        std::cerr << "AOO did not fill samples after its configured receive block\n";
        return 1;
    }
    processor.setRateAndBufferSizeDetails(48000.0, 128);
    processor.prepareToPlay(48000.0, 128);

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
    sendChannels->setValueNotifyingHost(0.5f);

    // Exercise RT-safe input gain, self-monitor (paramDry), and built-in JUCE DSP dynamics
    auto* dryParam = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramDry);
    const float prevDry = dryParam ? dryParam->getValue() : 1.0f;
    processor.setInputChannelGain(0, 1.5f);
    processor.applyInputDynamicsPreset(roominput::InputDynamicsPreset::Vocal);
    if (dryParam)
        dryParam->setValueNotifyingHost(0.5f);
    run(128, 0.25f);
    processor.applyInputDynamicsPreset(roominput::InputDynamicsPreset::Bypass);
    processor.setInputChannelGain(0, 1.0f);
    if (dryParam)
        dryParam->setValueNotifyingHost(0.0f);
    run(128, 0.25f);
    if (dryParam)
        dryParam->setValueNotifyingHost(prevDry);
    run(128, 0.25f); // settle gain/dynamics/dry ramps before baseline send meter check
    processor.getSendMeterSource().clearMaxNum(0);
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

    const juce::File backingWavFile =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sonoroom_rt_backing_test.wav");
    {
        backingWavFile.deleteFile();
        juce::WavAudioFormat wavFormat;
        if (auto stream = std::unique_ptr<juce::FileOutputStream>(backingWavFile.createOutputStream())) {
            std::unique_ptr<juce::OutputStream> outStream(std::move(stream));
            const auto opts =
                juce::AudioFormatWriterOptions{}.withSampleRate(44100.0).withNumChannels(2).withBitsPerSample(16);
            if (auto writer = wavFormat.createWriterFor(outStream, opts)) {
                juce::AudioBuffer<float> tone(2, 44100);
                for (int i = 0; i < 44100; ++i) {
                    const float s = 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * i / 44100.0f);
                    tone.setSample(0, i, s);
                    tone.setSample(1, i, -s);
                }
                writer->writeFromAudioSampleBuffer(tone, 0, 44100);
            }
        }
        if (!processor.loadBackingTrackFile(backingWavFile)) {
            std::cerr << "Failed to queue backing track WAV in RT test\n";
            backingWavFile.deleteFile();
            return 1;
        }
        // loadBackingTrackFile() decodes on the async loader thread; wait until ready.
        for (int waitIter = 0; waitIter < 200 && !processor.hasBackingTrack(); ++waitIter)
            juce::Thread::sleep(5);
        if (!processor.hasBackingTrack()) {
            std::cerr << "Failed to load backing track WAV in RT test\n";
            backingWavFile.deleteFile();
            return 1;
        }
        // Exercise the peer broadcast path (backingSendWorkBuffer -> AOO source) in a single
        // peer-connected block under [[clang::nonblocking]] without adding extra AOO symbolizations.
        auto& vts = processor.getValueTreeState();
        vts.getParameter(SonobusAudioProcessor::paramBackingTrackSendToRoom)->setValueNotifyingHost(1.0f);
        vts.getParameter(SonobusAudioProcessor::paramBackingTrackSendToStream)->setValueNotifyingHost(0.0f);
        vts.getParameter(SonobusAudioProcessor::paramBackingTrackMuted)->setValueNotifyingHost(0.0f);
        processor.setBackingTrackLooping(true);
        processor.playBackingTrack();
        juce::Thread::sleep(25);
        run(128, 0.0f);
        processor.stopBackingTrack();
    }

    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) != 0.0f) {
        std::cerr << "Oversized callback did not clear the unprocessed output tail\n";
        backingWavFile.deleteFile();
        return 1;
    }

    sendChannels->setValueNotifyingHost(0.0f);
    run(8192);

    juce::Timer::callAfterDelay(250, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    juce::MessageManager::getInstance()->runDispatchLoop();
    run(8192, 0.25f);
    if (audio.getMagnitude(4096, 4096) == 0.0f) {
        std::cerr << "Deferred preparation did not recover the oversized block"
                  << " (mag=" << audio.getMagnitude(4096, 4096) << ")\n";
        backingWavFile.deleteFile();
        return 1;
    }

    // AOO's known lock suppressions require symbolizing each receive chunk.
    // The peer paths are covered above; keep the larger stress loop bounded.
    processor.removeRemotePeer(0);
    if (processor.getNumberRemotePeers() != 0) {
        backingWavFile.deleteFile();
        return 1;
    }

    {
        // Verify lock-free backing track routing, stream isolation, metering, and anti-click ramps
        // with no loopback peer connected (so AOO loopback cannot feed peer audio into streamMix).
        auto& vts = processor.getValueTreeState();
        auto* sendToRoomParam = vts.getParameter(SonobusAudioProcessor::paramBackingTrackSendToRoom);
        auto* sendToStreamParam = vts.getParameter(SonobusAudioProcessor::paramBackingTrackSendToStream);
        auto* mutedParam = vts.getParameter(SonobusAudioProcessor::paramBackingTrackMuted);
        processor.beginStreamOutputBlock(true);
        processor.setSelfStreamMuted(false);
        sendToRoomParam->setValueNotifyingHost(1.0f);
        sendToStreamParam->setValueNotifyingHost(0.0f);
        mutedParam->setValueNotifyingHost(0.0f);
        processor.setBackingTrackLooping(true);
        processor.playBackingTrack();
        juce::Thread::sleep(25);
        // With Send to Room ON and Send to Stream OFF, streamMix must NOT receive backing track audio.
        run(256, 0.0f);
        run(256, 0.0f);
        float streamPeakOff = 0.0f;
        processor.consumeStreamMix(256, [&](const float* const* chans) {
            for (int i = 0; i < 256; ++i)
                streamPeakOff = juce::jmax(streamPeakOff, std::abs(chans[0][i]), std::abs(chans[1][i]));
        });
        if (streamPeakOff > 1e-4f) {
            std::cerr << "Backing track leaked into streamMix with Send to Stream OFF (peak=" << streamPeakOff << ")\n";
            backingWavFile.deleteFile();
            return 1;
        }
        // Output stereo meter must reflect the backing track on the monitor bus.
        if (processor.getOutputMeterSource().getMaxLevel(0) <= 1e-4f) {
            std::cerr << "Output stereo meter did not reflect active backing track\n";
            backingWavFile.deleteFile();
            return 1;
        }
        // Toggle Send to Stream ON mid-play: streamMix peak should match local monitor (not doubled / +6 dB).
        sendToStreamParam->setValueNotifyingHost(1.0f);
        run(256, 0.0f);
        run(256, 0.0f);
        const float monitorPeak = audio.getMagnitude(0, 0, 256);
        float streamPeakOn = 0.0f;
        processor.consumeStreamMix(256, [&](const float* const* chans) {
            for (int i = 0; i < 256; ++i)
                streamPeakOn = juce::jmax(streamPeakOn, std::abs(chans[0][i]), std::abs(chans[1][i]));
        });
        if (streamPeakOn <= 1e-4f || streamPeakOn > monitorPeak * 1.25f) {
            std::cerr << "Backing track streamMix level unexpected with Send to Stream ON (stream=" << streamPeakOn
                      << ", monitor=" << monitorPeak << ")\n";
            backingWavFile.deleteFile();
            return 1;
        }
        // Toggle micTestLoopback ON and OFF mid-play, and toggle mute ON and OFF.
        processor.setMicTestLoopback(true);
        run(128, 0.0f);
        processor.setMicTestLoopback(false);
        run(128, 0.0f);
        mutedParam->setValueNotifyingHost(1.0f);
        run(256, 0.0f);
        run(256, 0.0f);
        float streamPeakMuted = 0.0f;
        processor.consumeStreamMix(256, [&](const float* const* chans) {
            for (int i = 0; i < 256; ++i)
                streamPeakMuted = juce::jmax(streamPeakMuted, std::abs(chans[0][i]), std::abs(chans[1][i]));
        });
        if (streamPeakMuted > 1e-4f || audio.getMagnitude(0, 0, 256) > 1e-4f) {
            std::cerr << "Backing track mute did not silence monitor/stream outputs\n";
            backingWavFile.deleteFile();
            return 1;
        }
        mutedParam->setValueNotifyingHost(0.0f);
        processor.seekBackingTrackNormalized(0.5);
        juce::Thread::sleep(15);
        run(128, 0.0f);
        processor.stopBackingTrack();
        run(128, 0.0f);
        processor.clearBackingTrack();
        processor.beginStreamOutputBlock(false);
        backingWavFile.deleteFile();
    }

    std::mt19937 random(714);
    std::uniform_int_distribution<int> blockSize(64, 8192);
    for (int i = 0; i < 10000; ++i)
        run(blockSize(random));

    sendChannels->setValueNotifyingHost(0.5f);
    run(128, 0.25f); // settle one-block pan gain ramp after inputPostBuffer grew
    processor.getSendMeterSource().clearMaxNum(0);
    run(128, 0.25f);
    const float monoPeakAfterGrowth = processor.getSendMeterSource().getMaxOverallLevel(0);
    if (monoPeakBeforeGrowth <= 0.0f || std::abs(monoPeakAfterGrowth - monoPeakBeforeGrowth) > 0.0001f) {
        std::cerr << "Mono send gain changed after growing scratch capacity" << " (before=" << monoPeakBeforeGrowth
                  << " after=" << monoPeakAfterGrowth << ")\n";
        return 1;
    }

    // Verify dual-layer consumer demand gating: idle -> external stream -> monitor stream -> audition -> idle.
    {
        processor.setMasterInsertTarget(SonobusAudioProcessor::MasterInsertTarget::StreamMix);
        processor.setMasterMonitorStreamMixEnabled(false);
        processor.setSelfStreamAudition(false);
        processor.setSelfStreamMuted(false);
        processor.setSelfStreamGain(1.0f);
        processor.setSelfStreamPan(0.0f);
        processor.resetSelfStreamLoudness();

        // 1. Idle (no external consumer, no monitor, no audition, no Aux 2 self-send).
        processor.beginStreamOutputBlock(false);
        run(128, 0.25f);
        float peakL = -1.0f, peakR = -1.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        bool consumed = processor.consumeStreamMix(128, [](auto) {});
        if (consumed || peakL != 0.0f || peakR != 0.0f) {
            std::cerr << "Idle stream gating failed (consumed=" << consumed << " peakL=" << peakL << " peakR=" << peakR
                      << ")\n";
            return 1;
        }
        if (!(std::isinf(processor.getSelfStreamIntegratedLufs()) && processor.getSelfStreamIntegratedLufs() < 0.0f)) {
            std::cerr << "Idle SelfStream loudness meter was unexpectedly updated\n";
            return 1;
        }

        // 2. Wake up via external stream consumer (OBS Direct / virtual output).
        processor.beginStreamOutputBlock(true);
        run(128, 0.25f);
        float firstSample = 0.0f;
        float maxSample = 0.0f;
        consumed = processor.consumeStreamMix(128, [&](float* const* ch) {
            firstSample = std::abs(ch[0][0]);
            for (int i = 0; i < 128; ++i)
                maxSample = std::max(maxSample, std::abs(ch[0][i]));
        });
        processor.getSelfStreamPeaks(peakL, peakR);
        if (!consumed || maxSample <= 0.0f || peakL <= 0.0f || peakR <= 0.0f) {
            std::cerr << "External consumer wakeup failed (consumed=" << consumed << " max=" << maxSample
                      << " peakL=" << peakL << " peakR=" << peakR << ")\n";
            return 1;
        }
        if (firstSample >= maxSample) {
            std::cerr << "SelfStream wakeup did not smoothly ramp from zero (first=" << firstSample
                      << " max=" << maxSample << ")\n";
            return 1;
        }

        // 3. Return to idle, then wake up via SelfStream Audition only (StreamMix must remain idle).
        processor.beginStreamOutputBlock(false);
        run(128, 0.25f);
        processor.getSelfStreamPeaks(peakL, peakR);
        if (processor.consumeStreamMix(128, [](auto) {}) || peakL != 0.0f || peakR != 0.0f) {
            std::cerr << "Failed to return to idle after external consumer stopped\n";
            return 1;
        }

        processor.setSelfStreamAudition(true);
        processor.beginStreamOutputBlock(false);
        run(128, 0.25f);
        processor.getSelfStreamPeaks(peakL, peakR);
        if (processor.consumeStreamMix(128, [](auto) {}) || peakL <= 0.0f || peakR <= 0.0f) {
            std::cerr << "Audition-only mode should enable SelfStream while keeping StreamMix idle\n";
            return 1;
        }
        processor.setSelfStreamAudition(false);

        // 4. Wake up via Monitor StreamMix on StreamMix target.
        processor.setMasterMonitorStreamMixEnabled(true);
        processor.beginStreamOutputBlock(false);
        run(128, 0.25f);
        processor.getSelfStreamPeaks(peakL, peakR);
        if (!processor.consumeStreamMix(128, [](auto) {}) || peakL <= 0.0f || peakR <= 0.0f) {
            std::cerr << "Monitor StreamMix should wake both StreamMix and SelfStream\n";
            return 1;
        }
        processor.setMasterMonitorStreamMixEnabled(false);
        processor.beginStreamOutputBlock(false);
        run(128, 0.25f);
    }

    processor.releaseResources();
}
