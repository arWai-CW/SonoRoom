#include "../Source/SonobusPluginEditor.h"
#include "../Source/SonobusPluginProcessor.h"

#include <iostream>
#include <memory>

namespace
{
class RecordingAutoStopSpy final : public SonobusAudioProcessor::ClientListener
{
public:
    void recordingAutoStopped(SonobusAudioProcessor* /*comp*/, int stemCount, const juce::File& directory) override
    {
        ++autoStopCount;
        lastStemCount = stemCount;
        lastDirectory = directory;
    }

    int autoStopCount = 0;
    int lastStemCount = 0;
    juce::File lastDirectory;
};

bool verifyValidAudioFilesInDirectory(const juce::File& dir, double expectedSampleRate)
{
    if (!dir.isDirectory())
        return false;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto files = dir.findChildFiles(juce::File::findFiles, false, "*.wav;*.flac");
    {
        juce::String listing;
        for (const auto& f : files)
            listing << f.getFileName() << ":" << f.getSize() << " ";
        std::cerr << "DIAG: files " << listing.toStdString() << '\n';
    }
    if (files.isEmpty()) {
        std::cerr << "DIAG: no audio files in " << dir.getFullPathName().toStdString()
                  << " allChildren=" << dir.findChildFiles(juce::File::findFiles, false).size()
                  << " expectedRate=" << expectedSampleRate << '\n';
        return false;
    }

    for (const auto& file : files) {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader) {
            std::cerr << "DIAG: unreadable " << file.getFullPathName().toStdString() << " size=" << file.getSize()
                      << '\n';
            return false;
        }
        if (reader->sampleRate != expectedSampleRate) {
            std::cerr << "DIAG: rate mismatch " << reader->sampleRate << " vs expected " << expectedSampleRate
                      << " for " << file.getFullPathName().toStdString() << '\n';
            return false;
        }
        if (reader->lengthInSamples <= 0) {
            std::cerr << "DIAG: empty length " << reader->lengthInSamples << " for "
                      << file.getFullPathName().toStdString() << '\n';
            return false;
        }
    }
    return true;
}

void renderAudioBlocks(SonobusAudioProcessor& processor, int numBlocks, int blockSize)
{
    const int numChannels = juce::jmax(2, processor.getTotalNumOutputChannels());
    juce::AudioBuffer<float> buffer(numChannels, blockSize);
    juce::MidiBuffer midi;
    for (int block = 0; block < numBlocks; ++block) {
        buffer.clear();
        for (int ch = 0; ch < numChannels; ++ch) {
            auto* data = buffer.getWritePointer(ch);
            for (int i = 0; i < blockSize; ++i)
                data[i] = 0.1f * static_cast<float>((i % 32) - 16) / 16.0f;
        }
        processor.processBlock(buffer, midi);
    }
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("sonoroom_rec_lifecycle_test_" + juce::Uuid().toString());
    ok &= check(tempRoot.createDirectory().wasOk(), "create temp root directory");

    {
        auto processor = std::make_unique<SonobusAudioProcessor>();
        processor->setPlayConfigDetails(2, 2, 48000.0, 256);
        processor->prepareToPlay(48000.0, 256);
        processor->setDefaultRecordingDirectory(juce::URL(tempRoot));
        processor->setRecordFinishOpens(false);

        RecordingAutoStopSpy spy;
        processor->addClientListener(&spy);

        // 1. disconnectFromServer() auto-stops recording, fires listener, and finalizes readable WAV files.
        ok &= check(processor->startOneClickRecording(), "start first recording");
        ok &= check(processor->isRecordingToFile(), "recording active after start");
        const int expectedStems = processor->getActiveRecordingStemCount();
        ok &= check(expectedStems > 0, "active stem count > 0");
        renderAudioBlocks(*processor, 4, 256);

        processor->disconnectFromServer();

        ok &= check(!processor->isRecordingToFile(), "recording stopped immediately after disconnectFromServer");
        ok &= check(spy.autoStopCount == 1, "recordingAutoStopped fired once on disconnectFromServer");
        ok &= check(spy.lastStemCount == expectedStems, "recordingAutoStopped reported active stem count");
        ok &= check(spy.lastDirectory.isDirectory(), "recordingAutoStopped reported valid directory");
        ok &= check(verifyValidAudioFilesInDirectory(spy.lastDirectory, 48000.0),
                    "finalized WAV files are valid and non-empty");

        // Second disconnect should be a no-op for auto-stop notifications.
        processor->disconnectFromServer();
        ok &= check(spy.autoStopCount == 1, "repeated disconnectFromServer does not re-fire recordingAutoStopped");

        // 2. Adding a remote peer after leaving must not write into the previous recording folder,
        //    and starting a new take must create a separate recording folder.
        const auto firstDir = spy.lastDirectory;
        const int firstFileCount = firstDir.findChildFiles(juce::File::findFiles, false).size();
        processor->connectRemotePeer("127.0.0.1", 23456, "NextRoomPeer", "NextRoom");
        ok &= check(!processor->isRecordingToFile(), "adding peer after leave does not resume recording");
        ok &= check(firstDir.findChildFiles(juce::File::findFiles, false).size() == firstFileCount,
                    "new room peer does not write stems into previous recording directory");

        ok &= check(processor->startOneClickRecording(), "start second recording");
        renderAudioBlocks(*processor, 2, 256);
        processor->disconnectFromServer();
        const auto secondDir = spy.lastDirectory;
        ok &= check(secondDir.isDirectory() && secondDir != firstDir, "second recording uses a separate directory");
        ok &= check(firstDir.findChildFiles(juce::File::findFiles, false).size() == firstFileCount,
                    "first recording directory remains isolated");

        // 3. In-place room rebuild preserves active recording; normal leaveServerGroup stops it.
        ok &= check(processor->startOneClickRecording(), "start recording before in-place rebuild");
        const int stopsBeforeRebuild = spy.autoStopCount;

        AooServerConnectionInfo rebuildInfo;
        rebuildInfo.serverHost = "127.0.0.1";
        rebuildInfo.serverPort = 10998;
        rebuildInfo.userName = "RebuildUser";
        rebuildInfo.groupName = "ROOM1";
        ok &= check(processor->beginInPlaceRoomRebuild(rebuildInfo), "beginInPlaceRoomRebuild succeeds");
        ok &= check(processor->isInPlaceRoomRebuildActive(), "in-place rebuild flag active");
        ok &= check(processor->isRecordingToFile(), "beginInPlaceRoomRebuild preserves active recording");
        ok &= check(spy.autoStopCount == stopsBeforeRebuild, "beginInPlaceRoomRebuild does not fire auto-stop");

        processor->leaveServerGroup("ROOM1");
        ok &= check(processor->isRecordingToFile(), "leaveServerGroup during in-place rebuild preserves recording");
        ok &= check(spy.autoStopCount == stopsBeforeRebuild,
                    "leaveServerGroup during in-place rebuild does not fire auto-stop");

        // Now leaveServerGroup outside rebuild must stop recording.
        processor->cancelInPlaceRoomRebuild();
        ok &= check(processor->leaveServerGroup("ROOM1"), "leaveServerGroup succeeds outside rebuild");
        ok &= check(!processor->isRecordingToFile(), "leaveServerGroup stops active recording");
        ok &= check(spy.autoStopCount == stopsBeforeRebuild + 1, "leaveServerGroup fires recordingAutoStopped once");

        // 4. requestedQuit() blocks immediate quit when recording is active (even off-room).
        std::unique_ptr<juce::AudioProcessorEditor> baseEditor(processor->createEditor());
        auto* editor = dynamic_cast<SonobusAudioProcessorEditor*>(baseEditor.get());
        ok &= check(editor != nullptr, "created SonobusAudioProcessorEditor");
        if (editor != nullptr) {
            ok &= check(editor->requestedQuit(), "requestedQuit allows quit when disconnected and not recording");

            ok &= check(processor->startOneClickRecording(), "start recording for requestedQuit test");
            ok &= check(!editor->requestedQuit(), "requestedQuit prompts when recording is active");
            juce::ModalComponentManager::getInstance()->cancelAllModalComponents();

            ok &= check(processor->stopRecordingToFile(), "stop recording after requestedQuit test");
            ok &= check(!processor->isRecordingToFile(), "recording stopped");
            ok &= check(editor->requestedQuit(), "requestedQuit allows quit again once recording stopped");
        }

        processor->removeClientListener(&spy);
        processor->releaseResources();
    }

    tempRoot.deleteRecursively();

    if (!ok)
        return 1;

    std::cout << "room_recording_lifecycle_test: PASS\n";
    return 0;
}
