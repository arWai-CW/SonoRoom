// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell


#include "SonobusPluginProcessorInternal.h"

using namespace SonoAudio;


void SonobusAudioProcessor::setMetronomeMonitorDelayParams(SonoAudio::DelayParams & params)
{
    mMetChannelGroup.params.monitorDelayParams = params;
    // commit them now
    mMetChannelGroup.commitMonitorDelayParams();

    mRecMetChannelGroup.params.monitorDelayParams = params;
    mRecMetChannelGroup.commitMonitorDelayParams();
}


bool SonobusAudioProcessor::getMetronomeMonitorDelayParams(SonoAudio::DelayParams & retparams)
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


bool SonobusAudioProcessor::getMetronomeChannelDestStartAndCount(int & retstart, int & retcount)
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


void SonobusAudioProcessor::setFilePlaybackMonitorDelayParams(SonoAudio::DelayParams & params)
{
    mFilePlaybackChannelGroup.params.monitorDelayParams = params;
    // commit them now
    mFilePlaybackChannelGroup.commitMonitorDelayParams();

    mRecFilePlaybackChannelGroup.params.monitorDelayParams = params;
    mRecFilePlaybackChannelGroup.commitMonitorDelayParams();

}


bool SonobusAudioProcessor::getFilePlaybackMonitorDelayParams(SonoAudio::DelayParams & retparams)
{
    retparams = mFilePlaybackChannelGroup.params.monitorDelayParams;
    return true;
}


void SonobusAudioProcessor::setFilePlaybackDestStartAndCount(int start, int count)
{
    mFilePlaybackChannelGroup.params.monDestStartIndex = start;
    mFilePlaybackChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mFilePlaybackChannelGroup.commitMonitorDelayParams(); // need to do this too

    mRecFilePlaybackChannelGroup.params.monDestStartIndex = start;
    mRecFilePlaybackChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mRecFilePlaybackChannelGroup.commitMonitorDelayParams(); // need to do this too
}


bool SonobusAudioProcessor::getFilePlaybackDestStartAndCount(int & retstart, int & retcount)
{
    retstart = mFilePlaybackChannelGroup.params.monDestStartIndex;
    retcount = mFilePlaybackChannelGroup.params.monDestChannels;
    return true;
}


void SonobusAudioProcessor::setFilePlaybackGain(float gain)
{
    mFilePlaybackChannelGroup.params.gain = gain;
    mRecFilePlaybackChannelGroup.params.gain = gain;
    //mTransportSource.setGain(gain);
}


float SonobusAudioProcessor::getFilePlaybackGain() const
{
    return mFilePlaybackChannelGroup.params.gain;
    //return mTransportSource.getGain();
}


void SonobusAudioProcessor::setFilePlaybackMonitor(float mgain)
{
    mFilePlaybackChannelGroup.params.monitor = mgain;
    mRecFilePlaybackChannelGroup.params.monitor = mgain;
}


float SonobusAudioProcessor::getFilePlaybackMonitor() const
{
    return mFilePlaybackChannelGroup.params.monitor;
}


void SonobusAudioProcessor::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &mTransportSource) {
        if (!mTransportSource.isPlaying() && mTransportSource.getCurrentPosition() >= mTransportSource.getLengthInSeconds()) {
            // at end, return to start
            mTransportSource.setPosition(0.0);
        }

#if 0
        if (mSendChannels.get() == 0) {
            if (mTransportSource.isPlaying() && mSendPlaybackAudio.get()) {
                // override sending
                int srcchans = mCurrentAudioFileSource ? mCurrentAudioFileSource->getAudioFormatReader()->numChannels : 2;
                setRemotePeerOverrideSendChannelCount(-1, jmax(getMainBusNumInputChannels(), srcchans));
            }
            else if (!mTransportSource.isPlaying()) {
                // remove override
                setRemotePeerOverrideSendChannelCount(-1, -1);
            }
        }
#endif
    }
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
#if JUCE_ANDROID
    auto parentTree = AndroidDocument::fromDocument(parent);
    if (!parentTree.hasValue() && parent.isLocalFile())
        parentTree = AndroidDocument::fromFile(parent.getLocalFile());
    if (parentTree.hasValue()) {
        auto fileurl = parent.getChildURL(name);
        auto bname = File::getCurrentWorkingDirectory().getChildFile(name).getFileNameWithoutExtension();
        auto doc = parentTree.createChildDocumentWithTypeAndName(mimetype, bname);
        if (!doc.hasValue()) {
            if (fileurl.isLocalFile()) {
                auto file = fileurl.getLocalFile().getNonexistentSibling();
                name = file.getFileName();
                returl = URL(file);
                return std::unique_ptr<OutputStream>(file.createOutputStream());
            }
        } else {
            returl = doc.getUrl();
            return doc.createOutputStream();
        }
    }
    return nullptr;
#else
    juce::ignoreUnused(mimetype);
    URL fileurl = parent.getChildURL(name);
    if (fileurl.isLocalFile()) {
        auto file = fileurl.getLocalFile().getNonexistentSibling();
        name = file.getFileName();
        returl = URL(file);
        return std::unique_ptr<OutputStream>(file.createOutputStream());
    }
    return nullptr;
#endif
}

bool deleteExistingRecording(const URL& parent, const String& name)
{
#if JUCE_ANDROID
    auto childurl = parent.getChildURL(name);
    auto doc = AndroidDocument::fromDocument(childurl);
    if (doc.hasValue())
        return doc.deleteDocument();
    if (childurl.isLocalFile())
        return childurl.getLocalFile().deleteFile();
    return false;
#else
    URL fileurl = parent.getChildURL(name);
    if (fileurl.isLocalFile())
        return fileurl.getLocalFile().deleteFile();
    return false;
#endif
}

URL makeRecordingChildDirUrl(const URL& parent, const String& name)
{
#if JUCE_ANDROID
    auto parentTree = AndroidDocument::fromDocument(parent);
    if (!parentTree.hasValue() && parent.isLocalFile())
        parentTree = AndroidDocument::fromFile(parent.getLocalFile());
    if (parentTree.hasValue()) {
        auto childDir = parentTree.createChildDirectory(name);
        if (childDir.hasValue())
            return childDir.getUrl();
    } else {
        auto recdirurl = parent.getChildURL(name);
        if (recdirurl.isLocalFile()) {
            File recdir = recdirurl.getLocalFile().getNonexistentSibling();
            if (recdir.createDirectory())
                return URL(recdir);
        }
    }
    return URL();
#else
    auto recdirurl = parent.getChildURL(name);
    if (recdirurl.isLocalFile()) {
        File recdir = recdirurl.getLocalFile().getNonexistentSibling();
        if (recdir.createDirectory())
            return URL(recdir);
    }
    return URL();
#endif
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
    cfg.closeCallback = [sharedWriter]() mutable { sharedWriter.reset(); };
    return cfg;
}

} // namespace

bool SonobusAudioProcessor::startOneClickRecording()
{
    URL baseDir = mDefaultRecordDir;
#if !(JUCE_IOS || JUCE_ANDROID)
    if (baseDir.isEmpty()) {
        File fallback =
            File::getSpecialLocation(File::userMusicDirectory).getChildFile("SonoRoom").getChildFile("Recordings");
        baseDir = URL(fallback);
        mDefaultRecordDir = baseDir;
    }
#elif JUCE_IOS
    if (baseDir.isEmpty()) {
        baseDir = URL(File::getSpecialLocation(File::userDocumentsDirectory));
        mDefaultRecordDir = baseDir;
    }
#else
    if (baseDir.isEmpty()) {
        mLastError = TRANS("No recording directory configured");
        return false;
    }
#endif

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

    auto createWriter = [&](const URL& dir, String stemBaseName, int numChannels, URL& returl,
                            bool deduplicate) -> std::unique_ptr<AudioFormatWriter> {
        int stemQual = 0;
        String stemExt;
        String stemMime;
        auto stemFormat = makeRecordingAudioFormat(fileformat, numChannels, baseExt, stemQual, stemExt, stemMime);
        if (!stemFormat)
            return nullptr;

        std::string sanitized = roomrecorder::sanitizeStemName(stemBaseName.toStdString(), "Track");
        std::string finalStem = deduplicate ? roomrecorder::deduplicateStemName(sanitized, usedNames) : sanitized;

        String fileName = String::fromUTF8(finalStem.c_str()) + stemExt;
        fileName = File::createLegalFileName(fileName);

        if (auto fileStream = makeRecordingStream(dir, fileName, returl, stemMime)) {
            if (auto writer = stemFormat->createWriterFor(fileStream, AudioFormatWriter::Options{}
                                                                          .withSampleRate(sampleRate)
                                                                          .withNumChannels(numChannels)
                                                                          .withBitsPerSample(bitsPerSample)
                                                                          .withQualityOptionIndex(stemQual))) {
                return writer;
            }
            mLastError = TRANS("Error creating writer for ") + returl.toString(false);
            DBG(mLastError);
        } else {
            mLastError = TRANS("Error creating output file: ") + dir.getChildURL(fileName).toString(false);
            DBG(mLastError);
        }
        return nullptr;
    };

    if (recordOptions == RecordMix) {
        deleteExistingRecording(recordLocationUrl, usefile.getFileName());
        URL returl;
        if (auto writer = createWriter(recordLocationUrl, usefile.getFileNameWithoutExtension(), totalRecordingChannels,
                                       returl, false)) {
            if (mRecorderEngine.registerBusStem(roomrecorder::BusStem::Master,
                                                makeStemConfigFromWriter(std::move(writer), totalRecordingChannels))) {
                DBG("Started recording only mix file " << returl.toString(false));
                mainreturl = returl;
                activeRecDirUrl = recordLocationUrl;
                ret = true;
            }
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

        if (recordOptions & RecordMix) {
            URL returl;
            if (auto writer = createWriter(recdir, "00_Master", totalRecordingChannels, returl, true)) {
                if (mRecorderEngine.registerBusStem(
                        roomrecorder::BusStem::Master,
                        makeStemConfigFromWriter(std::move(writer), totalRecordingChannels))) {
                    DBG("Created master output file: " << returl.toString(false));
                    mainreturl = returl;
                    ret = true;
                }
            }
        }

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

            URL returl;
            if (auto writer = createWriter(recdir, "01_Self", mSelfRecordChannels, returl, true)) {
                if (mRecorderEngine.registerBusStem(roomrecorder::BusStem::Self,
                                                    makeStemConfigFromWriter(std::move(writer), mSelfRecordChannels))) {
                    DBG("Created self output file: " << returl.toString(false));
                    if (mainreturl.isEmpty())
                        mainreturl = returl;
                    ret = true;
                }
            }
        }

        if (recordOptions & RecordMixMinusSelf) {
            URL returl;
            if (auto writer = createWriter(recdir, "MixMinusSelf", totalRecordingChannels, returl, true)) {
                if (mRecorderEngine.registerBusStem(
                        roomrecorder::BusStem::MixMinus,
                        makeStemConfigFromWriter(std::move(writer), totalRecordingChannels))) {
                    DBG("Created mix-minus output file: " << returl.toString(false));
                    if (mainreturl.isEmpty())
                        mainreturl = returl;
                    ret = true;
                }
            }
        }

        if (recordOptions & RecordSharedAux1) {
            URL returl;
            if (auto writer = createWriter(recdir, "Aux1_SharedReverb", 2, returl, true)) {
                if (mRecorderEngine.registerBusStem(roomrecorder::BusStem::SharedAux1,
                                                    makeStemConfigFromWriter(std::move(writer), 2))) {
                    DBG("Created shared aux1 output file: " << returl.toString(false));
                    if (mainreturl.isEmpty())
                        mainreturl = returl;
                    ret = true;
                }
            }
        }

        if (recordOptions & RecordSharedAux2) {
            URL returl;
            if (auto writer = createWriter(recdir, "Aux2_SharedAux2", 2, returl, true)) {
                if (mRecorderEngine.registerBusStem(roomrecorder::BusStem::SharedAux2,
                                                    makeStemConfigFromWriter(std::move(writer), 2))) {
                    DBG("Created shared aux2 output file: " << returl.toString(false));
                    if (mainreturl.isEmpty())
                        mainreturl = returl;
                    ret = true;
                }
            }
        }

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
                const std::string cleanPeer = roomrecorder::sanitizeStemName(peer.userName.toStdString(), "Peer");
                const String userBaseName = String("02_") + String::fromUTF8(cleanPeer.c_str());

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

        const std::string cleanPeer = roomrecorder::sanitizeStemName(userName.toStdString(), "Peer");
        const std::string baseName = "02_" + cleanPeer;
        finalStem = roomrecorder::deduplicateStemName(baseName, mActiveRecordUsedNames);
    }

    if ((activeOpts & RecordIndividualUsers) == 0 || sampleRate <= 0.0)
        return false;

    const int numchan = jlimit(1, MAX_PANNERS, recvChannels > 0 ? recvChannels : 2);
    int stemQual = 0;
    String stemExt;
    String stemMime;
    auto stemFormat = makeRecordingAudioFormat(fileformat, numchan, baseExt, stemQual, stemExt, stemMime);
    if (!stemFormat)
        return false;

    String userfilename = File::createLegalFileName(String::fromUTF8(finalStem.c_str()) + stemExt);
    URL returl;
    if (auto fileStream = makeRecordingStream(dir, userfilename, returl, stemMime)) {
        if (auto writer = stemFormat->createWriterFor(fileStream, AudioFormatWriter::Options{}
                                                                      .withSampleRate(sampleRate)
                                                                      .withNumChannels(numchan)
                                                                      .withBitsPerSample(bitsPerSample)
                                                                      .withQualityOptionIndex(stemQual))) {
            if (mRecorderEngine.registerPeerStem(recorderId, makeStemConfigFromWriter(std::move(writer), numchan))) {
                DBG("Registered mid-session user stem: " << returl.toString(false));
                return true;
            }
        } else {
            DBG("Error creating mid-session user writer for " << returl.toString(false));
        }
    } else {
        DBG("Error creating mid-session user output file: " << dir.getChildURL(userfilename).toString(false));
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

void SonobusAudioProcessor::clearTransportURL()
{
    // unload the previous file source and delete it..
    mTransportSource.stop();
    {
        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        mPlaybackLoaded = false;
        mPlaybackChannels.store(2, std::memory_order_relaxed);
    }
    mTransportSource.setSource (nullptr);
    mCurrentAudioFileSource.reset();
    mCurrTransportURL = URL();
}


bool SonobusAudioProcessor::loadURLIntoTransport (const URL& audioURL)
{
    if (!mDiskThread.isThreadRunning()) {
        mDiskThread.startThread (Thread::Priority::normal);
    }

    // unload the previous file source and delete it..
    clearTransportURL();
    
    AudioFormatReader* reader = nullptr;
    
#if ! (JUCE_IOS || JUCE_ANDROID)
    if (audioURL.isLocalFile())
    {
        reader = mFormatManager.createReaderFor (audioURL.getLocalFile());
    }
    else
#endif
    {
        if (reader == nullptr) {
#if JUCE_ANDROID
            auto doc = AndroidDocument::fromDocument(audioURL);
            if (!doc.hasValue()) {
                DBG("Fallback to from file for audiourl: " << audioURL.toString(false));
                doc = AndroidDocument::fromFile(audioURL.getLocalFile());
            }

            if (doc.hasValue()) {
                if (doc.getInfo().canRead()) {

                    DBG("Opening Android doc: " << doc.getUrl().toString(false));
                    if (auto istr = doc.createInputStream()) {
                        reader = mFormatManager.createReaderFor (std::move(istr));
                    }
                }
                else {
                    DBG("No permission to read android doc with URL: " << audioURL.toString(false));
                }
            }
#else
            reader = mFormatManager.createReaderFor (audioURL.createInputStream(URL::InputStreamOptions(URL::ParameterHandling::inAddress)));
#endif
        }
    }


    if (reader != nullptr)
    {
        mCurrTransportURL = URL(audioURL);

        mCurrentAudioFileSource.reset (new AudioFormatReaderSource (reader, true));

        const int channels = jmin(MAX_CHANNELS, static_cast<int>(reader->numChannels));

        // ..and plug it into our transport source
        mTransportSource.setSource (mCurrentAudioFileSource.get(),
                                    65536,                   // tells it to buffer this many samples ahead
                                    &mDiskThread,                 // this is the background thread to use for reading-ahead
                                    reader->sampleRate,     // allows for sample rate correction
                                    channels);

        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        mPlaybackChannels.store(channels, std::memory_order_relaxed);
        mFilePlaybackChannelGroup.params.numChannels = channels;
        mFilePlaybackChannelGroup.commitMonitorDelayParams();
        mRecFilePlaybackChannelGroup.params.numChannels = channels;
        mRecFilePlaybackChannelGroup.commitMonitorDelayParams();
        mPlaybackLoaded = reader->lengthInSamples > 0;

        return true;
    }

    return false;
}
