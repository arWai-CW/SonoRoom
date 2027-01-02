// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"

using namespace SonoAudio;

void SonobusAudioProcessor::setMetronomeMonitorDelayParams(SonoAudio::DelayParams& params)
{
    mMetChannelGroup.params.monitorDelayParams = params;
    // commit them now
    mMetChannelGroup.commitMonitorDelayParams();

    mRecMetChannelGroup.params.monitorDelayParams = params;
    mRecMetChannelGroup.commitMonitorDelayParams();
}

bool SonobusAudioProcessor::getMetronomeMonitorDelayParams(SonoAudio::DelayParams& retparams)
{
    retparams = mMetChannelGroup.params.monitorDelayParams;
    return true;
}

void SonobusAudioProcessor::setMetronomeChannelDestStartAndCount(int start, int count)
{
    mMetChannelGroup.params.monDestStartIndex = start;
    mMetChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mMetChannelGroup.commitMonitorDelayParams(); // need to do this too

    mRecMetChannelGroup.params.monDestStartIndex = start;
    mRecMetChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mRecMetChannelGroup.commitMonitorDelayParams(); // need to do this too
}

bool SonobusAudioProcessor::getMetronomeChannelDestStartAndCount(int& retstart, int& retcount)
{
    retstart = mMetChannelGroup.params.monDestStartIndex;
    retcount = mMetChannelGroup.params.monDestChannels;
    return true;
}

void SonobusAudioProcessor::setMetronomePan(float pan)
{
    mMetChannelGroup.params.pan[0] = pan;
    mRecMetChannelGroup.params.pan[0] = pan;
}

float SonobusAudioProcessor::getMetronomePan() const
{
    return mMetChannelGroup.params.pan[0];
}

void SonobusAudioProcessor::setMetronomeGain(float gain)
{
    mState.getParameter(paramMetGain)->setValueNotifyingHost(mState.getParameter(paramMetGain)->convertTo0to1(gain));
}

float SonobusAudioProcessor::getMetronomeGain() const
{
    return mMetGain.get();
}

void SonobusAudioProcessor::setMetronomeMonitor(float mgain)
{
    mMetChannelGroup.params.monitor = mgain;
}

float SonobusAudioProcessor::getMetronomeMonitor() const
{
    return mMetChannelGroup.params.monitor;
}

bool SonobusAudioProcessor::loadBackingTrackFile(const File& file)
{
    const bool accepted = mBackingTrackPlayer.loadFile(file);
    if (accepted) {
        // Keep the personal playlist in sync when a track is chosen from the Mixer strip.
        const auto fullPath = file.getFullPathName().toStdString();
        int existing = -1;
        for (int i = 0; i < mBackingPlaylist.trackCount(); ++i) {
            if (mBackingPlaylist.trackPath(i) == fullPath) {
                existing = i;
                break;
            }
        }
        const int idx = existing >= 0 ? existing : mBackingPlaylist.addTrack(fullPath);
        if (idx >= 0) {
            mBackingPlaylist.setSelectedIndex(idx);
            saveBackingPlaylist();
        }
    }
    return accepted;
}

bool SonobusAudioProcessor::loadBackingTrackFileAndPlay(const File& file)
{
    const bool accepted = mBackingTrackPlayer.loadFileAndPlay(file);
    if (accepted) {
        const auto fullPath = file.getFullPathName().toStdString();
        int existing = -1;
        for (int i = 0; i < mBackingPlaylist.trackCount(); ++i) {
            if (mBackingPlaylist.trackPath(i) == fullPath) {
                existing = i;
                break;
            }
        }
        const int idx = existing >= 0 ? existing : mBackingPlaylist.addTrack(fullPath);
        if (idx >= 0) {
            mBackingPlaylist.setSelectedIndex(idx);
            saveBackingPlaylist();
        }
    }
    return accepted;
}

uint64_t SonobusAudioProcessor::getBackingTrackEosGeneration() const noexcept
{
    return mBackingTrackPlayer.getEosGeneration();
}

void SonobusAudioProcessor::setBackingTrackGain(float gain)
{
    if (auto* param = mState.getParameter(paramBackingTrackGain))
        param->setValueNotifyingHost(param->convertTo0to1(jlimit(0.0f, 1.0f, gain)));
}

void SonobusAudioProcessor::saveBackingPlaylist()
{
    if (mBackingPlaylistStoragePath.empty())
        return;
    const File target(String::fromUTF8(mBackingPlaylistStoragePath.c_str()));
    if (auto parent = target.getParentDirectory(); !parent.exists())
        parent.createDirectory();
    mBackingPlaylist.saveToFile(mBackingPlaylistStoragePath);
}

void SonobusAudioProcessor::addBackingPlaylistFiles(const StringArray& paths)
{
    std::vector<std::string> acceptedPaths;
    for (const auto& p : paths) {
        if (!roombacking::RoomBackingTrackPlayer::isSupportedAudioFileExtension(p))
            continue;
        const File file(p);
        if (!file.existsAsFile())
            continue;
        acceptedPaths.push_back(file.getFullPathName().toStdString());
    }
    if (acceptedPaths.empty())
        return;

    const bool hadSelection = mBackingPlaylist.selectedIndex() >= 0;
    const int firstAdded = mBackingPlaylist.addTracks(acceptedPaths);
    saveBackingPlaylist();
    if (firstAdded >= 0 && !hadSelection) {
        // Load the newly selected track at 0:00 without auto-playing on launch/add.
        startBackingPlaylistTrack(mBackingPlaylist.selectedIndex(), false);
    }
}

void SonobusAudioProcessor::startBackingPlaylistTrack(int index, bool play)
{
    auto& playlist = mBackingPlaylist;
    if (index < 0 || index >= playlist.trackCount())
        return;

    playlist.setSelectedIndex(index);
    saveBackingPlaylist();

    if (playlist.isMissing(index)) {
        // Missing files are skipped on Continue / RepeatPlaylist; StopAtEnd just stops.
        if (play) {
            const int next = playlist.nextIndexForMode(index, playlist.playbackMode());
            if (next >= 0 && next != index)
                startBackingPlaylistTrack(next, true);
            else
                mBackingTrackPlayer.pause();
        }
        return;
    }

    const File file(String::fromUTF8(playlist.trackPath(index).c_str()));
    mBackingTrackPlayer.setLooping(playlist.playbackMode() == roombacking::BackingPlaybackMode::RepeatOne);
    if (play)
        mBackingTrackPlayer.loadFileAndPlay(file);
    else
        mBackingTrackPlayer.loadFile(file);
}

void SonobusAudioProcessor::playBackingPlaylistTrack(int index)
{
    if (index < 0 || index >= mBackingPlaylist.trackCount())
        return;
    startBackingPlaylistTrack(index, true);
}

void SonobusAudioProcessor::selectBackingPlaylistTrack(int index)
{
    if (index < 0 || index >= mBackingPlaylist.trackCount())
        return;
    startBackingPlaylistTrack(index, false);
}

void SonobusAudioProcessor::removeBackingPlaylistTrack(int index)
{
    const bool wasSelected = mBackingPlaylist.selectedIndex() == index;
    const bool wasPlaying = isBackingTrackPlaying() && wasSelected;
    if (!mBackingPlaylist.removeTrack(index))
        return;
    saveBackingPlaylist();
    if (wasPlaying) {
        mBackingTrackPlayer.pause();
        mBackingTrackPlayer.clearTrack();
        if (mBackingPlaylist.selectedIndex() >= 0)
            startBackingPlaylistTrack(mBackingPlaylist.selectedIndex(), false);
    } else if (wasSelected && mBackingPlaylist.selectedIndex() >= 0) {
        startBackingPlaylistTrack(mBackingPlaylist.selectedIndex(), false);
    }
}

void SonobusAudioProcessor::moveBackingPlaylistTrack(int fromIndex, int toIndex)
{
    if (mBackingPlaylist.moveTrack(fromIndex, toIndex))
        saveBackingPlaylist();
}

void SonobusAudioProcessor::moveBackingPlaylistTrackUp(int index)
{
    if (mBackingPlaylist.moveTrackUp(index))
        saveBackingPlaylist();
}

void SonobusAudioProcessor::moveBackingPlaylistTrackDown(int index)
{
    if (mBackingPlaylist.moveTrackDown(index))
        saveBackingPlaylist();
}

void SonobusAudioProcessor::clearBackingPlaylist()
{
    mBackingPlaylist.clear();
    saveBackingPlaylist();
    clearBackingTrack();
}

void SonobusAudioProcessor::setBackingPlaylistMode(roombacking::BackingPlaybackMode mode)
{
    mBackingPlaylist.setPlaybackMode(mode);
    saveBackingPlaylist();
    mBackingTrackPlayer.setLooping(mBackingPlaylist.playbackMode() == roombacking::BackingPlaybackMode::RepeatOne);
}

void SonobusAudioProcessor::setBackingPlaylistVolume(double volume)
{
    mBackingPlaylist.setVolume(volume);
    saveBackingPlaylist();
    setBackingTrackGain(static_cast<float>(mBackingPlaylist.volume()));
}

void SonobusAudioProcessor::pollBackingPlaylistOnTimer()
{
    if (!mBackingPlaylistInitDone) {
        mBackingPlaylistInitDone = true;
        mLastBackingEosGeneration = mBackingTrackPlayer.getEosGeneration();
        auto& playlist = mBackingPlaylist;
        if (playlist.trackCount() > 0) {
            int selected = playlist.selectedIndex();
            if (selected < 0)
                selected = playlist.firstPlayableIndex();
            if (selected >= 0 && !playlist.isMissing(selected)) {
                playlist.setSelectedIndex(selected);
                mBackingTrackPlayer.setLooping(playlist.playbackMode() ==
                                               roombacking::BackingPlaybackMode::RepeatOne);
                // Restore the selected track at 0:00 - never auto-play on launch.
                mBackingTrackPlayer.loadFile(
                    File(String::fromUTF8(playlist.trackPath(selected).c_str())));
            }
        }
    }

    const uint64_t eosGen = mBackingTrackPlayer.getEosGeneration();
    if (eosGen != mLastBackingEosGeneration) {
        mLastBackingEosGeneration = eosGen;
        handleBackingTrackEos();
    }

    if (mPendingBackingAdvanceAtMs > 0.0 && Time::getMillisecondCounterHiRes() >= mPendingBackingAdvanceAtMs) {
        const int nextIndex = mPendingBackingAdvanceIndex;
        mPendingBackingAdvanceIndex = -1;
        mPendingBackingAdvanceAtMs = 0.0;
        if (nextIndex >= 0)
            startBackingPlaylistTrack(nextIndex, true);
    }
}

void SonobusAudioProcessor::handleBackingTrackEos()
{
    const auto mode = mBackingPlaylist.playbackMode();
    if (mBackingPlaylist.trackCount() <= 0)
        return;
    if (mode == roombacking::BackingPlaybackMode::StopAtEnd)
        return;
    if (mode == roombacking::BackingPlaybackMode::RepeatOne) {
        // Looping is normally handled by the engine; if it was toggled off, restart here.
        mBackingTrackPlayer.play();
        return;
    }
    const int next = mBackingPlaylist.nextIndexAfterEos(mBackingPlaylist.selectedIndex());
    if (next < 0)
        return;
    // Leave a short (~30 ms) clean silence gap before the next track starts.
    mPendingBackingAdvanceIndex = next;
    mPendingBackingAdvanceAtMs = Time::getMillisecondCounterHiRes() + 30.0;
}

void SonobusAudioProcessor::clearBackingTrack()
{
    mBackingTrackPlayer.clearTrack();
    mBackingTrackPeakL.store(0.0f, std::memory_order_relaxed);
    mBackingTrackPeakR.store(0.0f, std::memory_order_relaxed);
}

void SonobusAudioProcessor::playBackingTrack() noexcept
{
    mBackingTrackPlayer.play();
}

void SonobusAudioProcessor::pauseBackingTrack() noexcept
{
    mBackingTrackPlayer.pause();
}

void SonobusAudioProcessor::stopBackingTrack() noexcept
{
    mBackingTrackPlayer.stop();
}

void SonobusAudioProcessor::toggleBackingTrackPlayPause() noexcept
{
    mBackingTrackPlayer.togglePlayPause();
}

void SonobusAudioProcessor::seekBackingTrackSeconds(double seconds) noexcept
{
    mBackingTrackPlayer.seekToSeconds(seconds);
}

void SonobusAudioProcessor::seekBackingTrackNormalized(double norm) noexcept
{
    mBackingTrackPlayer.seekToNormalized(norm);
}

void SonobusAudioProcessor::setBackingTrackLooping(bool loop) noexcept
{
    mBackingTrackPlayer.setLooping(loop);
}

bool SonobusAudioProcessor::isBackingTrackLooping() const noexcept
{
    return mBackingTrackPlayer.isLooping();
}

bool SonobusAudioProcessor::isBackingTrackPlaying() const noexcept
{
    return mBackingTrackPlayer.isPlaying();
}

bool SonobusAudioProcessor::hasBackingTrack() const noexcept
{
    return mBackingTrackPlayer.hasTrack();
}

double SonobusAudioProcessor::getBackingTrackCurrentSeconds() const noexcept
{
    return mBackingTrackPlayer.getCurrentSeconds();
}

double SonobusAudioProcessor::getBackingTrackDurationSeconds() const noexcept
{
    return mBackingTrackPlayer.getDurationSeconds();
}

double SonobusAudioProcessor::getBackingTrackProgressNormalized() const noexcept
{
    return mBackingTrackPlayer.getProgressNormalized();
}

String SonobusAudioProcessor::getBackingTrackName() const
{
    return mBackingTrackPlayer.getTrackName();
}

String SonobusAudioProcessor::getBackingTrackErrorMessage() const
{
    return mBackingTrackPlayer.getErrorMessage();
}

String SonobusAudioProcessor::getBackingTrackWildcardFilters() const
{
    return mBackingTrackPlayer.getSupportedWildcardFilters();
}

void SonobusAudioProcessor::getBackingTrackPeaks(float& outLeft, float& outRight) const noexcept
{
    outLeft = mBackingTrackPeakL.exchange(0.0f, std::memory_order_relaxed);
    outRight = mBackingTrackPeakR.exchange(0.0f, std::memory_order_relaxed);
}

void SonobusAudioProcessor::setBackingTrackSendGain(float gain)
{
    if (auto* param = mState.getParameter(paramBackingTrackSendGain))
        param->setValueNotifyingHost(param->convertTo0to1(jlimit(0.0f, 1.0f, gain)));
}

namespace
{

std::unique_ptr<AudioFormat> makeRecordingAudioFormat(SonobusAudioProcessor::RecordFileFormat fileformat,
                                                      int numChannels, const String& extHint, int& qualindex,
                                                      String& fileExt, String& mimeType)
{
    qualindex = 0;
    const String lowerExt = extHint.toLowerCase();

    SonobusAudioProcessor::RecordFileFormat resolved = fileformat;
    if (resolved == SonobusAudioProcessor::FileFormatAuto) {
        if (lowerExt == ".flac")
            resolved = SonobusAudioProcessor::FileFormatFLAC;
        else if (lowerExt == ".ogg")
            resolved = SonobusAudioProcessor::FileFormatOGG;
        else
            resolved = SonobusAudioProcessor::FileFormatWAV;
    }

    if (resolved == SonobusAudioProcessor::FileFormatFLAC && numChannels > 8)
        resolved = SonobusAudioProcessor::FileFormatWAV;

    if (resolved == SonobusAudioProcessor::FileFormatFLAC) {
        fileExt = ".flac";
        mimeType = "audio/flac";
        return std::make_unique<FlacAudioFormat>();
    }
    if (resolved == SonobusAudioProcessor::FileFormatWAV) {
        fileExt = ".wav";
        mimeType = "audio/wav";
        return std::make_unique<WavAudioFormat>();
    }
    if (resolved == SonobusAudioProcessor::FileFormatOGG) {
        qualindex = 8; // ~256 kbps
        fileExt = ".ogg";
        mimeType = "audio/ogg";
        return std::make_unique<OggVorbisAudioFormat>();
    }
    return nullptr;
}

std::unique_ptr<OutputStream> makeRecordingStream(const URL& parent, String& name, URL& returl, const String& mimetype)
{
    juce::ignoreUnused(mimetype);
    URL fileurl = parent.getChildURL(name);
    if (fileurl.isLocalFile()) {
        auto file = fileurl.getLocalFile().getNonexistentSibling();
        name = file.getFileName();
        returl = URL(file);
        return std::unique_ptr<OutputStream>(file.createOutputStream());
    }
    return nullptr;
}

bool deleteExistingRecording(const URL& parent, const String& name)
{
    URL fileurl = parent.getChildURL(name);
    if (fileurl.isLocalFile())
        return fileurl.getLocalFile().deleteFile();
    return false;
}

URL makeRecordingChildDirUrl(const URL& parent, const String& name)
{
    auto recdirurl = parent.getChildURL(name);
    if (recdirurl.isLocalFile()) {
        File recdir = recdirurl.getLocalFile().getNonexistentSibling();
        if (recdir.createDirectory())
            return URL(recdir);
    }
    return URL();
}

roomrecorder::StemConfig makeStemConfigFromWriter(std::unique_ptr<AudioFormatWriter> writer, int numChannels)
{
    auto sharedWriter = std::shared_ptr<AudioFormatWriter>(std::move(writer));
    roomrecorder::StemConfig cfg;
    cfg.numChannels = numChannels;
    cfg.ringCapacitySamples = roomrecorder::kDefaultRingCapacity;
    cfg.writeCallback = [sharedWriter](const float* const* channels, int nCh, int nSamples) {
        if (!sharedWriter || nSamples <= 0)
            return false;
        return sharedWriter->writeFromFloatArrays(channels, nCh, nSamples);
    };
    // Flush explicitly before releasing the writer: WAV/FLAC headers and buffered
    // samples must be on disk before closeCallback returns, since callers (and
    // tests) read the files right after stopRecordingToFile().
    cfg.closeCallback = [sharedWriter]() mutable {
        if (sharedWriter)
            sharedWriter->flush();
        sharedWriter.reset();
    };
    return cfg;
}

struct RecordingWriterSpec {
    SonobusAudioProcessor::RecordFileFormat fileFormat = SonobusAudioProcessor::FileFormatWAV;
    String baseExt;
    double sampleRate = 48000.0;
    int bitsPerSample = 24;
};

std::string makePeerStemBaseName(const String& userName)
{
    return "02_" + roomrecorder::sanitizeStemName(userName.toStdString(), "Peer");
}

std::unique_ptr<AudioFormatWriter> createRecordingWriter(const URL& dir, const std::string& stemName, int numChannels,
                                                         const RecordingWriterSpec& spec, URL& returl,
                                                         String* errorOut = nullptr)
{
    int stemQual = 0;
    String stemExt;
    String stemMime;
    auto stemFormat = makeRecordingAudioFormat(spec.fileFormat, numChannels, spec.baseExt, stemQual, stemExt, stemMime);
    if (!stemFormat)
        return nullptr;

    String fileName = File::createLegalFileName(String::fromUTF8(stemName.c_str()) + stemExt);

    if (auto fileStream = makeRecordingStream(dir, fileName, returl, stemMime)) {
        if (auto writer = stemFormat->createWriterFor(fileStream, AudioFormatWriter::Options{}
                                                                      .withSampleRate(spec.sampleRate)
                                                                      .withNumChannels(numChannels)
                                                                      .withBitsPerSample(spec.bitsPerSample)
                                                                      .withQualityOptionIndex(stemQual))) {
            return writer;
        }
        if (errorOut != nullptr)
            *errorOut = TRANS("Error creating writer for ") + returl.toString(false);
        else
            DBG("Error creating mid-session user writer for " << returl.toString(false));
    } else {
        if (errorOut != nullptr)
            *errorOut = TRANS("Error creating output file: ") + dir.getChildURL(fileName).toString(false);
        else
            DBG("Error creating mid-session user output file: " << dir.getChildURL(fileName).toString(false));
    }
    return nullptr;
}

} // namespace

bool SonobusAudioProcessor::startOneClickRecording()
{
    URL baseDir = mDefaultRecordDir;
    if (baseDir.isEmpty()) {
        File fallback =
            File::getSpecialLocation(File::userMusicDirectory).getChildFile("SonoRoom").getChildFile("Recordings");
        baseDir = URL(fallback);
        mDefaultRecordDir = baseDir;
    }

    if (baseDir.isLocalFile()) {
        File dir = baseDir.getLocalFile();
        if (!dir.exists() && !dir.createDirectory()) {
            mLastError = TRANS("Could not create recording directory: ") + dir.getFullPathName();
            return false;
        }
    }

    const String baseName = Time::getCurrentTime().formatted("SonoRoom_%Y-%m-%d_%H-%M-%S");
    String folderName = baseName;
    if (baseDir.isLocalFile()) {
        File root = baseDir.getLocalFile();
        int suffix = 2;
        while (root.getChildFile(folderName).exists()) {
            folderName = baseName + "_" + String(suffix++);
        }
    }

    URL returl;
    return startRecordingToFile(baseDir, folderName, returl, RecordDefaultOptions, FileFormatDefault);
}

bool SonobusAudioProcessor::startRecordingToFile(const URL& recordLocationUrl, const String& filename, URL& mainreturl,
                                                 uint32 recordOptions, RecordFileFormat fileformat)
{
    stopRecordingToFile();

    const double sampleRate = getSampleRate();
    if (sampleRate <= 0.0)
        return false;

    if (fileformat == FileFormatDefault)
        fileformat = mDefaultRecordingFormat;

    if (recordOptions == RecordDefaultOptions)
        recordOptions = mDefaultRecordingOptions;

    const int bitsPerSample = mDefaultRecordingBitsPerSample;

    totalRecordingChannels = getMainBusNumOutputChannels();
    if (totalRecordingChannels <= 0)
        totalRecordingChannels = 2;

    File usefile = File::getCurrentWorkingDirectory().getChildFile(filename);
    int qualindex = 0;
    String baseExt;
    String baseMime;

    auto audioFormat = makeRecordingAudioFormat(fileformat, totalRecordingChannels, usefile.getFileExtension(),
                                                qualindex, baseExt, baseMime);
    if (!audioFormat) {
        mLastError = TRANS("Could not find format for filename");
        DBG(mLastError);
        return false;
    }
    usefile = usefile.withFileExtension(baseExt);

    bool ret = false;
    URL activeRecDirUrl;
    std::unordered_set<std::string> usedNames;

    const RecordingWriterSpec writerSpec{fileformat, baseExt, sampleRate, bitsPerSample};

    auto createWriter = [&](const URL& dir, const String& stemBaseName, int numChannels, URL& returl,
                            bool deduplicate) -> std::unique_ptr<AudioFormatWriter> {
        const std::string sanitized = roomrecorder::sanitizeStemName(stemBaseName.toStdString(), "Track");
        const std::string finalStem = deduplicate ? roomrecorder::deduplicateStemName(sanitized, usedNames) : sanitized;

        String error;
        auto writer = createRecordingWriter(dir, finalStem, numChannels, writerSpec, returl, &error);
        if (!writer && error.isNotEmpty()) {
            mLastError = error;
            DBG(mLastError);
        }
        return writer;
    };

    auto registerBus = [&](const URL& dir, roomrecorder::BusStem stem, const String& stemBaseName, int numChannels,
                           bool deduplicate, const char* logPrefix, bool overwriteMainUrl = false) -> bool {
        juce::ignoreUnused(logPrefix);
        URL returl;
        if (auto writer = createWriter(dir, stemBaseName, numChannels, returl, deduplicate)) {
            if (mRecorderEngine.registerBusStem(stem, makeStemConfigFromWriter(std::move(writer), numChannels))) {
                DBG(logPrefix << returl.toString(false));
                if (overwriteMainUrl || mainreturl.isEmpty())
                    mainreturl = returl;
                ret = true;
                return true;
            }
        }
        return false;
    };

    if (recordOptions == RecordMix) {
        deleteExistingRecording(recordLocationUrl, usefile.getFileName());
        if (registerBus(recordLocationUrl, roomrecorder::BusStem::Master, usefile.getFileNameWithoutExtension(),
                        totalRecordingChannels, false, "Started recording only mix file ", true)) {
            activeRecDirUrl = recordLocationUrl;
        }
    } else {
        auto recdir = makeRecordingChildDirUrl(recordLocationUrl, usefile.getFileNameWithoutExtension());
        if (recdir.isEmpty()) {
            mLastError = TRANS("Error creating directory for recording: ") +
                         recordLocationUrl.getChildURL(usefile.getFileNameWithoutExtension()).toString(false);
            DBG(mLastError);
            return false;
        }
        activeRecDirUrl = recdir;

        if (recordOptions & RecordMix)
            registerBus(recdir, roomrecorder::BusStem::Master, "00_Master", totalRecordingChannels, true,
                        "Created master output file: ", true);

        if (recordOptions & RecordSelf) {
            int selfChans = 0;
            for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
                const int chans = jmax(0, mInputChannelGroups[i].params.numChannels);
                mSelfRecordChans[i] = chans;
                selfChans += chans;
            }
            for (int i = mInputChannelGroupCount; i < MAX_CHANGROUPS; ++i)
                mSelfRecordChans[i] = 0;

            mSelfRecordChannels = jlimit(
                1, MAX_PANNERS, selfChans > 0 ? selfChans : mActiveInputChannels.load(std::memory_order_relaxed));

            registerBus(recdir, roomrecorder::BusStem::Self, "01_Self", mSelfRecordChannels, true,
                        "Created self output file: ");
        }

        if (recordOptions & RecordMixMinusSelf)
            registerBus(recdir, roomrecorder::BusStem::MixMinus, "MixMinusSelf", totalRecordingChannels, true,
                        "Created mix-minus output file: ");

        if (recordOptions & RecordSharedAux1)
            registerBus(recdir, roomrecorder::BusStem::SharedAux1, "Aux1_SharedReverb", 2, true,
                        "Created shared aux1 output file: ");

        if (recordOptions & RecordSharedAux2)
            registerBus(recdir, roomrecorder::BusStem::SharedAux2, "Aux2_SharedAux2", 2, true,
                        "Created shared aux2 output file: ");

        if (recordOptions & RecordIndividualUsers) {
            struct PeerSnap {
                uint64_t recorderId = 0;
                String userName;
                int recvChannels = 2;
            };
            std::vector<PeerSnap> peers;
            {
                const ScopedReadLock sl(mCoreLock);
                peers.reserve(static_cast<std::size_t>(mRemotePeers.size()));
                for (auto* remote : mRemotePeers) {
                    if (!remote)
                        continue;
                    if (remote->recorderId == 0)
                        remote->recorderId = mNextPeerRecorderId.fetch_add(1, std::memory_order_relaxed);
                    peers.push_back(
                        {remote->recorderId, remote->userName, remote->recvChannels > 0 ? remote->recvChannels : 2});
                }
            }

            for (const auto& peer : peers) {
                const int numchan = jlimit(1, MAX_PANNERS, peer.recvChannels);
                const String userBaseName = String::fromUTF8(makePeerStemBaseName(peer.userName).c_str());

                URL returl;
                if (auto writer = createWriter(recdir, userBaseName, numchan, returl, true)) {
                    if (mRecorderEngine.registerPeerStem(peer.recorderId,
                                                         makeStemConfigFromWriter(std::move(writer), numchan))) {
                        DBG("Created user output file: " << returl.toString(false));
                        if (mainreturl.isEmpty())
                            mainreturl = returl;
                        ret = true;
                    }
                } else {
                    DBG("Error creating user output file: " << userBaseName);
                }
            }
        }
    }

    if (ret) {
        {
            std::lock_guard<std::mutex> lock(mRecordingMetaMutex);
            mActiveRecordDirUrl = activeRecDirUrl;
            mActiveRecordFormat = fileformat;
            mActiveRecordBitsPerSample = bitsPerSample;
            mActiveRecordQualityIndex = qualindex;
            mActiveRecordSampleRate = sampleRate;
            mActiveRecordOptions = recordOptions;
            mActiveRecordExt = baseExt;
            mActiveRecordMime = baseMime;
            mActiveRecordUsedNames = std::move(usedNames);
            if (activeRecDirUrl.isLocalFile())
                mLastRecordingDir = activeRecDirUrl.getLocalFile();
            else
                mLastRecordingDir = File();
        }

        if (!mRecorderEngine.beginSession(roomrecorder::kDefaultDrainIntervalMs)) {
            mRecorderEngine.endSession();
            return false;
        }
    } else {
        mRecorderEngine.endSession();
    }

    sendRemotePeerInfoUpdate();
    return ret;
}

bool SonobusAudioProcessor::registerPeerRecorderStem(uint64_t recorderId, const String& userName, int recvChannels)
{
    if (recorderId == 0 || !mRecorderEngine.isActive() || mRecorderEngine.hasPeerStem(recorderId))
        return false;

    URL dir;
    RecordFileFormat fileformat = FileFormatWAV;
    int bitsPerSample = 24;
    double sampleRate = 48000.0;
    uint32 activeOpts = 0;
    String baseExt;
    std::string finalStem;

    {
        std::lock_guard<std::mutex> lock(mRecordingMetaMutex);
        if ((mActiveRecordOptions & RecordIndividualUsers) == 0 || mActiveRecordDirUrl.isEmpty())
            return false;
        dir = mActiveRecordDirUrl;
        fileformat = mActiveRecordFormat;
        bitsPerSample = mActiveRecordBitsPerSample;
        sampleRate = mActiveRecordSampleRate;
        activeOpts = mActiveRecordOptions;
        baseExt = mActiveRecordExt;

        finalStem = roomrecorder::deduplicateStemName(makePeerStemBaseName(userName), mActiveRecordUsedNames);
    }

    if ((activeOpts & RecordIndividualUsers) == 0 || sampleRate <= 0.0)
        return false;

    const int numchan = jlimit(1, MAX_PANNERS, recvChannels > 0 ? recvChannels : 2);
    const RecordingWriterSpec writerSpec{fileformat, baseExt, sampleRate, bitsPerSample};
    URL returl;
    if (auto writer = createRecordingWriter(dir, finalStem, numchan, writerSpec, returl)) {
        if (mRecorderEngine.registerPeerStem(recorderId, makeStemConfigFromWriter(std::move(writer), numchan))) {
            DBG("Registered mid-session user stem: " << returl.toString(false));
            return true;
        }
    }
    return false;
}

void SonobusAudioProcessor::unregisterPeerRecorderStem(uint64_t recorderId)
{
    if (recorderId == 0)
        return;
    mRecorderEngine.unregisterPeerStem(recorderId);
}

bool SonobusAudioProcessor::stopRecordingToFile()
{
    const bool wasActive = mRecorderEngine.isActive() || mRecorderEngine.getActiveStemCount() > 0;
    mRecorderEngine.endSession();

    {
        std::lock_guard<std::mutex> lock(mRecordingMetaMutex);
        mActiveRecordDirUrl = URL();
        mActiveRecordOptions = 0;
        mActiveRecordUsedNames.clear();
    }

    if (wasActive)
        sendRemotePeerInfoUpdate();

    return wasActive;
}

bool SonobusAudioProcessor::stopRecordingForSessionEnd()
{
    if (!isRecordingToFile())
        return false;

    if (mAutoStopRecordingInProgress.exchange(true, std::memory_order_acq_rel))
        return false;

    const int stemCount = getActiveRecordingStemCount();
    const bool stopped = stopRecordingToFile();
    mAutoStopRecordingInProgress.store(false, std::memory_order_release);

    if (!stopped)
        return false;

    const auto dir = getLastRecordingDirectory();
    clientListeners.call(&SonobusAudioProcessor::ClientListener::recordingAutoStopped, this, stemCount, dir);
    return true;
}

bool SonobusAudioProcessor::isRecordingToFile() const
{
    return mRecorderEngine.isActive();
}

double SonobusAudioProcessor::getElapsedRecordTime() const
{
    const double sr = getSampleRate();
    if (sr <= 0.0)
        return 0.0;
    return static_cast<double>(mRecorderEngine.getElapsedSamples()) / sr;
}

juce::File SonobusAudioProcessor::getLastRecordingDirectory() const
{
    std::lock_guard<std::mutex> lock(mRecordingMetaMutex);
    return mLastRecordingDir;
}

uint64_t SonobusAudioProcessor::getRecordingDroppedSamples() const
{
    return mRecorderEngine.getTotalDroppedSamples();
}

int SonobusAudioProcessor::getActiveRecordingStemCount() const
{
    return mRecorderEngine.getActiveStemCount();
}
