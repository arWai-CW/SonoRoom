// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

/*
  ==============================================================================

   This file is part of the JUCE library.
   Copyright (c) 2017 - ROLI Ltd.

   JUCE is an open source library subject to commercial or open-source
   licensing.

   By using JUCE, you agree to the terms of both the JUCE 5 End-User License
   Agreement and JUCE 5 Privacy Policy (both updated and effective as of the
   27th April 2017).

   End User License Agreement: www.juce.com/juce-5-licence
   Privacy Policy: www.juce.com/juce-5-privacy-policy

   Or: You may also use this code under the terms of the GPL v3 (see
   www.gnu.org/licenses).

   JUCE IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

  ==============================================================================
*/

//#if JUCE_MODULE_AVAILABLE_juce_audio_plugin_client
//extern juce::AudioProcessor* JUCE_API JUCE_CALLTYPE createPluginFilterOfType (juce::AudioProcessor::WrapperType type);
//#endif

#if JUCE_MODULE_AVAILABLE_juce_audio_plugin_client
#include <juce_audio_plugin_client/detail/juce_CreatePluginFilter.h>
#endif

#include "CrossPlatformUtils.h"

// HACK
#include "SonobusPluginEditor.h"
#include "RoomStyle.h"

#include <limits>
#include <algorithm>
#include <atomic>
#include <mutex>

#include "RoomAudioFormat.h"
#include "RoomAudioWatchdog.h"
#include "RoomDeviceBuffer.h"
#include "RoomPersistentState.h"
#include "RoomDrawerLayout.h"
#if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
#include "RoomStreamOutput.h"
#endif

namespace juce
{

//==============================================================================
/**
    An object that creates and plays a standalone instance of an AudioProcessor.

    The object will create your processor using the same createPluginFilter()
    function that the other plugin wrappers use, and will run it through the
    computer's audio/MIDI devices using AudioDeviceManager and AudioProcessorPlayer.

    @tags{Audio}
*/
class StandalonePluginHolder    : private AudioIODeviceCallback,
                                  private Timer
{
public:
    //==============================================================================
    /** Structure used for the number of inputs and outputs. */
    struct PluginInOuts   { short numIns, numOuts; };

    //==============================================================================
    /** Creates an instance of the default plugin.

        The settings object can be a PropertySet that the class should use to store its
        settings - the takeOwnershipOfSettings indicates whether this object will delete
        the settings automatically when no longer needed. The settings can also be nullptr.

        A default device name can be passed in.

        Preferably a complete setup options object can be used, which takes precedence over
        the preferredDefaultDeviceName and allows you to select the input & output device names,
        sample rate, buffer size etc.

        In all instances, the settingsToUse will take precedence over the "preferred" options if not null.
    */
    StandalonePluginHolder(PropertySet* settingsToUse, bool takeOwnershipOfSettings = true,
                           const String& preferredDefaultDeviceName = String(),
                           const AudioDeviceManager::AudioDeviceSetup* preferredSetupOptions = nullptr,
                           const Array<PluginInOuts>& channels = Array<PluginInOuts>(),
                           bool shouldAutoOpenMidiDevices = false, bool allowAutoReconnect = true)

        : settings(settingsToUse, takeOwnershipOfSettings), channelConfiguration(channels), shouldMuteInput(var(false)),
          autoOpenMidiDevices(shouldAutoOpenMidiDevices), allowAutoReconnectOnLoad(allowAutoReconnect),
          shouldOverrideSampleRate(var(true)), allowBluetoothInput(var(false)), shouldCheckForNewVersion(var(true))
    {
        persistentSaveWriter = std::make_unique<
            roompersistentstate::CoalescingAsyncWriter<SonobusAudioProcessor::PersistentStateSnapshot>>(
            [this](SonobusAudioProcessor::PersistentStateSnapshot&& snapshot, std::uint64_t) {
                writePersistentSnapshotToSettings(snapshot);
            });

        createPlugin();

        auto props = settings->getAllProperties();
        for (auto & prop : props.getAllKeys()) {
            DBG("state key: " << prop );
        }

        auto inChannels = (channelConfiguration.size() > 0 ? channelConfiguration[0].numIns
                                                           : processor->getMainBusNumInputChannels());

        if (preferredSetupOptions != nullptr)
            options.reset (new AudioDeviceManager::AudioDeviceSetup (*preferredSetupOptions));

        auto audioInputRequired = (inChannels > 0);

        if (audioInputRequired && RuntimePermissions::isRequired (RuntimePermissions::recordAudio)
            && ! RuntimePermissions::isGranted (RuntimePermissions::recordAudio))
            RuntimePermissions::request (RuntimePermissions::recordAudio,
                                         [this, preferredDefaultDeviceName] (bool granted) { init (granted, preferredDefaultDeviceName); });
        else
            init (audioInputRequired, preferredDefaultDeviceName);
    }

    void init (bool enableAudioInput, const String& preferredDefaultDeviceName)
    {
        setupAudioDevices (enableAudioInput, preferredDefaultDeviceName, options.get());
        reloadPluginState();
        updateSafeLatencyCodec();
        startPlaying();

       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        if (settings != nullptr)
            streamOutput.restore (*settings);
        streamOutput.service (deviceManager);
       #endif

        startTimer (500);
    }

    virtual ~StandalonePluginHolder()
    {
        stopTimer();
        if (persistentSaveWriter != nullptr)
            persistentSaveWriter->shutdown();
        settingsAlive.store(false, std::memory_order_release);

        deletePlugin();
        shutDownAudioDevices();
    }

    //==============================================================================
    virtual void createPlugin()
    {
      #if JUCE_MODULE_AVAILABLE_juce_audio_plugin_client
        auto newProcessor = juce::createPluginFilterOfType(AudioProcessor::wrapperType_Standalone);
#else
        AudioProcessor::setTypeOfNextNewPlugin (AudioProcessor::wrapperType_Standalone);
        std::unique_ptr<AudioProcessor> newProcessor (createPluginFilter());
        AudioProcessor::setTypeOfNextNewPlugin (AudioProcessor::wrapperType_Undefined);
#endif
        jassert (newProcessor != nullptr); // Your createPluginFilter() function must return a valid object!

        newProcessor->disableNonMainBuses();

        newProcessor->setRateAndBufferSizeDetails (48000, 256);

        const ScopedLock lock (deviceManager.getAudioCallbackLock());
        processor.swap (newProcessor);

        if (auto* sonobusprocessor = dynamic_cast<SonobusAudioProcessor*> (processor.get()))
        {
            sonobusprocessor->onPersistentStateChanged = [this]
            {
                persistentSaveDirty.store (true, std::memory_order_release);
                persistentSaveDirtyAtMs.store (Time::currentTimeMillis(), std::memory_order_release);
            };
        }
    }

    virtual void deletePlugin()
    {
        stopPlaying();
        std::unique_ptr<AudioProcessor> oldProcessor;
        {
            const ScopedLock lock (deviceManager.getAudioCallbackLock());
            oldProcessor.swap (processor);
        }
    }

    static String getFilePatterns (const String& fileSuffix)
    {
        if (fileSuffix.isEmpty())
            return {};

        return (fileSuffix.startsWithChar ('.') ? "*" : "*.") + fileSuffix;
    }

    //==============================================================================
    Value& getMuteInputValue()                           { return shouldMuteInput; }
    bool getProcessorHasPotentialFeedbackLoop() const    { return processorHasPotentialFeedbackLoop; }

    Value& getShouldOverrideSampleRateValue()                           { return shouldOverrideSampleRate; }
    Value& getShouldCheckForNewVersionValue()                           { return shouldCheckForNewVersion; }
    Value& getAllowBluetoothInputValue()                           { return allowBluetoothInput; }

    StringArray& getRecentSetupFiles()                           { return recentSetupFiles; }
    String& getLastRecentsFolder()                           { return lastRecentsSetupFolder; }

    //==============================================================================
    File getLastFile() const
    {
        File f;

        if (settings != nullptr)
            f = File (settings->getValue ("lastStateFile"));

        if (f == File())
            f = File::getSpecialLocation (File::userDocumentsDirectory);

        return f;
    }

    void setLastFile (const FileChooser& fc)
    {
        if (settings != nullptr)
            settings->setValue ("lastStateFile", fc.getResult().getFullPathName());
    }

    /** Pops up a dialog letting the user save the processor's state to a file. */
    void askUserToSaveState(const String& fileSuffix = String())
    {
        stateFileChooser =
            std::make_unique<FileChooser>(TRANS("Save current state"), getLastFile(), getFilePatterns(fileSuffix));
        auto flags = FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles |
                     FileBrowserComponent::warnAboutOverwriting;

        stateFileChooser->launchAsync(flags, [this](const FileChooser& fc) {
            if (fc.getResult() == File{})
                return;

            setLastFile(fc);

            MemoryBlock data;
            processor->getStateInformation(data);

            if (!fc.getResult().replaceWithData(data.getData(), data.getSize())) {
                auto opts = MessageBoxOptions::makeOptionsOk(AlertWindow::WarningIcon, TRANS("Error while saving"),
                                                             TRANS("Couldn't write to the specified file!"));
                messageBox = AlertWindow::showScopedAsync(opts, nullptr);
            }
        });
    }

    /** Pops up a dialog letting the user re-load the processor's state from a file. */
    void askUserToLoadState(const String& fileSuffix = String())
    {
        stateFileChooser =
            std::make_unique<FileChooser>(TRANS("Load a saved state"), getLastFile(), getFilePatterns(fileSuffix));
        auto flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles;

        stateFileChooser->launchAsync(flags, [this](const FileChooser& fc) {
            if (fc.getResult() == File{})
                return;

            setLastFile(fc);

            MemoryBlock data;

            if (fc.getResult().loadFileAsData(data)) {
                processor->setStateInformation(data.getData(), (int)data.getSize());
            } else {
                auto opts = MessageBoxOptions::makeOptionsOk(AlertWindow::WarningIcon, TRANS("Error while loading"),
                                                             TRANS("Couldn't read from the specified file!"));
                messageBox = AlertWindow::showScopedAsync(opts, nullptr);
            }
        });
    }

    //==============================================================================
    void startPlaying() { player.setProcessor(processor.get()); }

    void stopPlaying()
    {
        player.setProcessor (nullptr);
    }

    //==============================================================================
    // Computes the min/max input/output channel limits used for the audio
    // device selector, both for the standalone settings dialog and for the
    // device selector embedded in the room surface's side drawer.
    void computeAudioChannelLimits(int& minNumInputs, int& maxNumInputs,
                                   int& minNumOutputs, int& maxNumOutputs) const
    {
        minNumInputs  = std::numeric_limits<int>::max(); maxNumInputs  = 0;
        minNumOutputs = std::numeric_limits<int>::max(); maxNumOutputs = 0;

        auto updateMinAndMax = [] (int newValue, int& minValue, int& maxValue)
        {
            minValue = jmin (minValue, newValue);
            maxValue = jmax (maxValue, newValue);
        };

        if (channelConfiguration.size() > 0)
        {
            auto defaultConfig = channelConfiguration.getReference (0);
            updateMinAndMax ((int) defaultConfig.numIns,  minNumInputs,  maxNumInputs);
            updateMinAndMax ((int) defaultConfig.numOuts, minNumOutputs, maxNumOutputs);
        }

        auto updateBusLimits = [&] (bool input, int& minChannels, int& maxChannels)
        {
            if (auto* bus = processor->getBus (input, 0))
            {
                updateMinAndMax (bus->getMaxSupportedChannels(128), minChannels, maxChannels);
                updateMinAndMax (bus->getDefaultLayout().size(), minChannels, maxChannels);
                for (int channels : { 0, 1 })
                    if (bus->isNumberOfChannelsSupported(channels))
                        updateMinAndMax (channels, minChannels, maxChannels);
            }
        };
        updateBusLimits (true, minNumInputs, maxNumInputs);
        updateBusLimits (false, minNumOutputs, maxNumOutputs);

        minNumInputs  = jmin (minNumInputs,  maxNumInputs);
        minNumOutputs = jmin (minNumOutputs, maxNumOutputs);
    }

    /** Creates the full audio settings component (device selector, send
        format, automatic latency, stream output controls and feedback-loop
        mute) for embedding in an editor-owned container such as a drawer.
        The caller owns the returned component. */
    std::unique_ptr<Component> createSettingsComponent()
    {
        int minNumInputs, maxNumInputs, minNumOutputs, maxNumOutputs;
        computeAudioChannelLimits (minNumInputs, maxNumInputs, minNumOutputs, maxNumOutputs);
        return std::make_unique<SettingsComponent> (*this, deviceManager,
                                                    minNumInputs, maxNumInputs,
                                                    minNumOutputs, maxNumOutputs);
    }

    /** Shows an audio properties dialog box modally. */
    void showAudioSettingsDialog(Component* centreAround)
    {
        DialogWindow::LaunchOptions o;

        int minNumInputs, maxNumInputs, minNumOutputs, maxNumOutputs;
        computeAudioChannelLimits (minNumInputs, maxNumInputs, minNumOutputs, maxNumOutputs);

        o.content.setOwned (new SettingsComponent (*this, deviceManager,
                                                          minNumInputs,
                                                          maxNumInputs,
                                                          minNumOutputs,
                                                          maxNumOutputs));
#if JUCE_WINDOWS || JUCE_MAC
        o.content->setSize(500, 628);
#elif JUCE_LINUX
        o.content->setSize (500, 600);
#else
        o.content->setSize (500, 550);
#endif

        //o.dialogTitle                   = TRANS("Audio/MIDI Settings");
        o.dialogTitle                   = TRANS("Audio Settings");
        o.dialogBackgroundColour        = o.content->getLookAndFeel().findColour (ResizableWindow::backgroundColourId);
        o.escapeKeyTriggersCloseButton  = true;
        o.componentToCentreAround       = centreAround;
        o.useNativeTitleBar             = true;
        o.resizable                     = false;

        audioSettingsDialog = o.launchAsync();
    }

    void saveAudioDeviceState()
    {
        std::lock_guard<std::mutex> ioLock(settingsIoMutex);
        if (settings != nullptr)
        {
            std::unique_ptr<XmlElement> xml (deviceManager.createStateXml());

            settings->setValue ("audioSetup", xml.get());

            settings->setValue ("shouldOverrideSampleRate", (bool) shouldOverrideSampleRate.getValue());
            settings->setValue ("shouldCheckForNewVersion", (bool) shouldCheckForNewVersion.getValue());
            settings->setValue ("allowBluetoothInput", (bool) allowBluetoothInput.getValue());
            settings->setValue ("automaticSafeLatency", automaticSafeLatency);
            settings->setValue ("explicitSendFormat", explicitSendFormat);

            auto recentSetupXml = std::make_unique<XmlElement>("PATHLIST");
            for (auto fname : recentSetupFiles) {
                auto pathchild = recentSetupXml->createNewChildElement("PATH");
                pathchild->addTextElement(fname);
            }

            settings->setValue ("recentSetupFiles", recentSetupXml.get());
            settings->setValue ("lastRecentsSetupFolder", lastRecentsSetupFolder);

            auto props = settings->getAllProperties();
            for (auto & prop : props.getAllKeys()) {
                DBG("after state key: " << prop );
            }

            if (auto* propertiesFile = dynamic_cast<PropertiesFile*>(settings.get()))
                propertiesFile->saveIfNeeded();
        }
    }

    void reloadAudioDeviceState (bool enableAudioInput,
                                 const String& preferredDefaultDeviceName,
                                 const AudioDeviceManager::AudioDeviceSetup* preferredSetupOptions)
    {
        std::unique_ptr<XmlElement> savedState;

        std::unique_ptr<AudioDeviceManager::AudioDeviceSetup> prefSetupOptions;

        if (preferredSetupOptions) {
            prefSetupOptions = std::make_unique<AudioDeviceManager::AudioDeviceSetup>(*preferredSetupOptions);
        }

        if (settings != nullptr)
        {
            savedState = settings->getXmlValue ("audioSetup");

            shouldOverrideSampleRate.setValue (settings->getBoolValue ("shouldOverrideSampleRate", (bool) shouldOverrideSampleRate.getValue()));
            shouldCheckForNewVersion.setValue (settings->getBoolValue ("shouldCheckForNewVersion", (bool) shouldCheckForNewVersion.getValue()));
            allowBluetoothInput.setValue (settings->getBoolValue ("allowBluetoothInput", (bool) allowBluetoothInput.getValue()));
            automaticSafeLatency = settings->getBoolValue ("automaticSafeLatency", true);
            explicitSendFormat = settings->getBoolValue ("explicitSendFormat", false);

            auto setupfiles = settings->getXmlValue("recentSetupFiles");
            if (setupfiles) {
                recentSetupFiles.clearQuick();
                for (int i=0; i < setupfiles->getNumChildElements(); ++i) {
                    auto child = setupfiles->getChildElement(i);
                    if (child->getNumChildElements() > 0 && child->getFirstChildElement()->isTextElement()) {
                        auto fname = child->getFirstChildElement()->getText();
                        recentSetupFiles.add(fname);
                    }
                }
                DBG("Loaded recent setups: " << recentSetupFiles.joinIntoString("\n"));
            }

            lastRecentsSetupFolder = settings->getValue("lastRecentsSetupFolder", lastRecentsSetupFolder);

            shouldMuteInput.setValue(settings->getBoolValue("shouldMuteInput", false));

            // now remove samplerate from saved state if necessary
            // as well as preferredSetupOptions
            if (!((bool)shouldOverrideSampleRate.getValue())) {
                DBG("NOT OVERRIDING SAMPLERATE");
                if (savedState && savedState->hasAttribute("audioDeviceRate")) {
                    savedState->removeAttribute("audioDeviceRate");
                }
                if (prefSetupOptions) {
                    prefSetupOptions->sampleRate = 0;
                }
            }
        }

        auto totalInChannels  = processor->getMainBusNumInputChannels();
        auto totalOutChannels = processor->getMainBusNumOutputChannels();

        if (channelConfiguration.size() > 0)
        {
            auto defaultConfig = channelConfiguration.getReference (0);
            totalInChannels  = defaultConfig.numIns;
            totalOutChannels = defaultConfig.numOuts;
        }

       #if JUCE_WINDOWS
        if (! savedState)
            for (auto* type : deviceManager.getAvailableDeviceTypes())
                if (type->getTypeName() == "ASIO" && ! type->getDeviceNames().isEmpty())
                {
                    deviceManager.setCurrentAudioDeviceType (type->getTypeName(), false);
                    break;
                }
       #endif

        deviceManager.initialise (enableAudioInput ? totalInChannels : 0,
                                  totalOutChannels,
                                  savedState.get(),
                                  true,
                                  preferredDefaultDeviceName,
                                  prefSetupOptions.get());

       #if JUCE_WINDOWS
        if (deviceManager.getCurrentAudioDevice() == nullptr
            && deviceManager.getCurrentAudioDeviceType() != "Windows Audio")
        {
            deviceManager.setCurrentAudioDeviceType ("Windows Audio", false);
            deviceManager.initialise (enableAudioInput ? totalInChannels : 0,
                                      totalOutChannels, nullptr, true);
        }
       #endif

        // SonoRoom: prefer 48000 Hz when automatic safe latency manages the device and
        // no explicit sample rate override is set, avoiding 44.1k<->48k resampling for Opus.
        if (automaticSafeLatency && ! (bool) shouldOverrideSampleRate.getValue())
            if (auto* device = deviceManager.getCurrentAudioDevice())
                if (device->getAvailableSampleRates().contains (48000.0)
                    && device->getCurrentSampleRate() != 48000.0)
                {
                    auto setup = deviceManager.getAudioDeviceSetup();
                    setup.sampleRate = 48000.0;
                    deviceManager.setAudioDeviceSetup (setup, true);
                }
    }

    //==============================================================================
    void savePluginStateAsync()
    {
        if (settings == nullptr || processor == nullptr)
            return;

        if (auto* sonobusprocessor = dynamic_cast<SonobusAudioProcessor*>(processor.get())) {
            auto snapshot = sonobusprocessor->capturePersistentStateSnapshot(true, true, false);
            if (snapshot.isValid() && persistentSaveWriter != nullptr) {
                persistentSaveWriter->submit(std::move(snapshot));
                return;
            }
        }

        savePluginState();
    }

    void flushPendingPluginStateSaves()
    {
        if (persistentSaveWriter != nullptr)
            persistentSaveWriter->waitUntilIdle();
    }

    void discardPendingPluginStateSaves()
    {
        if (persistentSaveWriter != nullptr)
            persistentSaveWriter->discardPendingAndWait();
    }

    void savePluginState()
    {
        if (settings == nullptr || processor == nullptr)
            return;

        if (persistentSaveWriter != nullptr)
            persistentSaveWriter->discardPendingAndWait();

        auto* sonobusprocessor = dynamic_cast<SonobusAudioProcessor*>(processor.get());
        if (sonobusprocessor != nullptr) {
            auto snapshot = sonobusprocessor->capturePersistentStateSnapshot(true, true, true);
            const String xmlString = snapshot.toXmlString(XmlElement::TextFormat().singleLine().withoutHeader());

            std::lock_guard<std::mutex> ioLock(settingsIoMutex);
            if (xmlString.isNotEmpty()) {
                settings->setValue("filterStateXML", xmlString);
                // remove old binary one
                settings->removeValue("filterState");
            } else {
                // failed for some reason try it binary-style
                MemoryBlock data;
                processor->getStateInformation (data);
                settings->setValue ("filterState", data.toBase64Encoding());
            }

            if (auto* propertiesFile = dynamic_cast<PropertiesFile*> (settings.get()))
                propertiesFile->saveIfNeeded();
            return;
        }

        MemoryBlock data;
        processor->getStateInformation(data);
        std::lock_guard<std::mutex> ioLock(settingsIoMutex);
        settings->setValue("filterState", data.toBase64Encoding());

        if (auto* propertiesFile = dynamic_cast<PropertiesFile*>(settings.get()))
            propertiesFile->saveIfNeeded();
    }

    void reloadPluginState()
    {
        if (settings != nullptr)
        {
            MemoryBlock data;
            auto * sonobusprocessor = dynamic_cast<SonobusAudioProcessor*>(processor.get());

            if (sonobusprocessor != nullptr && settings->containsKey("filterStateXML")) {
                String filtxml = settings->getValue ("filterStateXML");
                data.replaceAll(filtxml.toUTF8(), filtxml.getNumBytesAsUTF8());
                if (data.getSize() > 0) {
                    sonobusprocessor->setStateInformationWithOptions (data.getData(), (int) data.getSize(), true, true, true, allowAutoReconnectOnLoad);
                    return;
                }
            }

            if (data.fromBase64Encoding (settings->getValue ("filterState")) && data.getSize() > 0) {
                if (sonobusprocessor != nullptr)
                    sonobusprocessor->setStateInformationWithOptions (data.getData(), (int) data.getSize(), true, true, false, allowAutoReconnectOnLoad);
                else
                    processor->setStateInformation (data.getData(), (int) data.getSize());
            }
        }
    }

    //==============================================================================
    static StandalonePluginHolder* getInstance();

    //==============================================================================
    OptionalScopedPointer<PropertySet> settings;
    std::unique_ptr<AudioProcessor> processor;
    AudioDeviceManager deviceManager;
    AudioProcessorPlayer player;
    Array<PluginInOuts> channelConfiguration;

    // don't avoid feedback loop by default
    bool processorHasPotentialFeedbackLoop = false;
    std::atomic<bool> persistentSaveDirty { false };
    std::atomic<int64> persistentSaveDirtyAtMs { 0 };
    Value shouldMuteInput;
    AudioBuffer<float> emptyBuffer;
    bool autoOpenMidiDevices;
    const bool allowAutoReconnectOnLoad;

    Value shouldOverrideSampleRate;
    Value allowBluetoothInput;

    Value shouldCheckForNewVersion;
    StringArray recentSetupFiles;
    String  lastRecentsSetupFolder;

    std::unique_ptr<AudioDeviceManager::AudioDeviceSetup> options;
    Array<MidiDeviceInfo> lastMidiDevices;

    std::unique_ptr<FileChooser> stateFileChooser;
    ScopedMessageBox messageBox;

private:
#if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
    roomstream::Output streamOutput;
#endif
    Component::SafePointer<DialogWindow> audioSettingsDialog;
    bool automaticSafeLatency = true;
    bool explicitSendFormat = false;
    AudioDeviceManager::AudioDeviceSetup observedSetup;
    uint32 deviceBufferCheckStarted = 0;
    uint32 deviceBufferProbeDelay = 1000;
    int observedXRuns = 0;
    uint32 lastXRunTime = 0;
    bool bufferNeedsIncrease = false;
    RoomAudioWatchdog::State audioWatchdogState;
    std::mutex settingsIoMutex;
    std::atomic<bool> settingsAlive{true};
    std::unique_ptr<roompersistentstate::CoalescingAsyncWriter<SonobusAudioProcessor::PersistentStateSnapshot>>
        persistentSaveWriter;

    void writePersistentSnapshotToSettings(const SonobusAudioProcessor::PersistentStateSnapshot& snapshot)
    {
        if (!snapshot.isValid() || !settingsAlive.load(std::memory_order_acquire))
            return;

        const String xmlString = snapshot.toXmlString(XmlElement::TextFormat().singleLine().withoutHeader());
        if (xmlString.isEmpty())
            return;

        std::lock_guard<std::mutex> ioLock(settingsIoMutex);
        if (!settingsAlive.load(std::memory_order_acquire) || settings == nullptr)
            return;

        settings->setValue("filterStateXML", xmlString);
        settings->removeValue("filterState");

        if (auto* propertiesFile = dynamic_cast<PropertiesFile*>(settings.get()))
            propertiesFile->saveIfNeeded();
    }

    void checkAudioWatchdog()
    {
        auto* sono = dynamic_cast<SonobusAudioProcessor*>(processor.get());
        auto* device = deviceManager.getCurrentAudioDevice();
        const bool playing = device != nullptr && device->isPlaying();
        const bool settingsOpen = audioSettingsDialog != nullptr && audioSettingsDialog->isShowing();
        if (!sono || !playing)
        {
            RoomAudioWatchdog::reset(audioWatchdogState);
            return;
        }
        const auto nowMs = static_cast<std::int64_t>(Time::getMillisecondCounter());
        if (RoomAudioWatchdog::checkAndAdvance(audioWatchdogState, playing, settingsOpen,
                                               nowMs, sono->getLastProcessBlockMs()))
        {
            const auto setup = deviceManager.getAudioDeviceSetup();
            deviceManager.setAudioDeviceSetup(setup, true);
        }
    }

    void updateSafeLatencyCodec()
    {
        if (auto* sono = dynamic_cast<SonobusAudioProcessor*>(processor.get()))
            sono->setAutomaticSafeCodec(automaticSafeLatency && !explicitSendFormat);
    }

    void updateDeviceBuffer()
    {
        auto* sono = dynamic_cast<SonobusAudioProcessor*>(processor.get());
        auto* device = deviceManager.getCurrentAudioDevice();
        if (!automaticSafeLatency || !sono || !device || !device->isPlaying())
            return;

        const auto setup = deviceManager.getAudioDeviceSetup();
        const auto now = Time::getMillisecondCounter();
        const auto xruns = deviceManager.getXRunCount();
        if (setup != observedSetup || !deviceBufferCheckStarted || xruns < observedXRuns)
        {
            observedSetup = setup;
            deviceBufferCheckStarted = now;
            observedXRuns = xruns;
            bufferNeedsIncrease = xruns > 0;
            lastXRunTime = now;
            return;
        }
        if (xruns > observedXRuns)
        {
            observedXRuns = xruns;
            bufferNeedsIncrease = true;
            lastXRunTime = now;
        }
        if ((audioSettingsDialog != nullptr && audioSettingsDialog->isShowing())
            || sono->isConnectedToServer() || sono->getNumberRemotePeers() > 0 || sono->isRecordingToFile())
            return;

        auto sizes = device->getAvailableBufferSizes();
        sizes.sort();
        const int current = device->getCurrentBufferSizeSamples();
        const auto desired = RoomDeviceBuffer::desiredSize(sizes, current, now - deviceBufferCheckStarted,
            now - lastXRunTime, deviceBufferProbeDelay, bufferNeedsIncrease);
        if (desired == current)
            return;

        auto target = setup;
        target.bufferSize = desired;
        const auto error = deviceManager.setAudioDeviceSetup(target, true);
        if (error.isNotEmpty())
            deviceManager.setAudioDeviceSetup(setup, true);
        deviceBufferCheckStarted = now;
        observedSetup = deviceManager.getAudioDeviceSetup();
        observedXRuns = deviceManager.getXRunCount();
        bufferNeedsIncrease = observedXRuns > 0;
        lastXRunTime = now;
        deviceBufferProbeDelay = desired > current || error.isNotEmpty() ? RoomDeviceBuffer::recoveryDelayMs : 30000;
    }

    /*  This class can be used to ensure that audio callbacks use buffers with a
        predictable maximum size.

        On some platforms (such as iOS 10), the expected buffer size reported in
        audioDeviceAboutToStart may be smaller than the blocks passed to
        audioDeviceIOCallbackWithContext. This can lead to out-of-bounds reads if the render
        callback depends on additional buffers which were initialised using the
        smaller size.

        As a workaround, this class will ensure that the render callback will
        only ever be called with a block with a length less than or equal to the
        expected block size.
    */
    class CallbackMaxSizeEnforcer  : public AudioIODeviceCallback
    {
    public:
        explicit CallbackMaxSizeEnforcer (AudioIODeviceCallback& callbackIn)
            : inner (callbackIn) {}

        void audioDeviceAboutToStart (AudioIODevice* device) override
        {
            maximumSize = device->getCurrentBufferSizeSamples();
            storedInputChannels .resize ((size_t) device->getActiveInputChannels() .countNumberOfSetBits());
            storedOutputChannels.resize ((size_t) device->getActiveOutputChannels().countNumberOfSetBits());


            inner.audioDeviceAboutToStart (device);
        }

        void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                               int numInputChannels,
                                               float* const* outputChannelData,
                                               int numOutputChannels,
                                               int numSamples,
                                               const AudioIODeviceCallbackContext& context) override
        {
            jassertquiet ((int) storedInputChannels.size()  == numInputChannels);
            jassertquiet ((int) storedOutputChannels.size() == numOutputChannels);

            int position = 0;

            while (position < numSamples)
            {
                const auto blockLength = jmin (maximumSize, numSamples - position);

                initChannelPointers (inputChannelData,  storedInputChannels,  position);
                initChannelPointers (outputChannelData, storedOutputChannels, position);

                inner.audioDeviceIOCallbackWithContext (storedInputChannels.data(),
                                                        (int) storedInputChannels.size(),
                                                        storedOutputChannels.data(),
                                                        (int) storedOutputChannels.size(),
                                                        blockLength,
                                                        context);

                position += blockLength;
            }
        }

        void audioDeviceStopped() override
        {
            inner.audioDeviceStopped();
        }

    private:
        struct GetChannelWithOffset
        {
            int offset;

            template <typename Ptr>
            auto operator() (Ptr ptr) const noexcept -> Ptr { return ptr + offset; }
        };

        template <typename Ptr, typename Vector>
        void initChannelPointers (Ptr&& source, Vector&& target, int offset)
        {
            std::transform (source, source + target.size(), target.begin(), GetChannelWithOffset { offset });
        }

        AudioIODeviceCallback& inner;
        int maximumSize = 0;
        std::vector<const float*> storedInputChannels;
        std::vector<float*> storedOutputChannels;
    };

    CallbackMaxSizeEnforcer maxSizeEnforcer { *this };

    //==============================================================================
    class SettingsComponent : public Component, public roomdrawer::ResponsiveDrawerContent, private Timer
    {
    public:
        SettingsComponent (StandalonePluginHolder& pluginHolder,
                           AudioDeviceManager& deviceManagerToUse,
                           int minAudioInputChannels,
                           int maxAudioInputChannels,
                           int minAudioOutputChannels,
                           int maxAudioOutputChannels)
            : owner (pluginHolder),
              deviceSelector (deviceManagerToUse,
                              minAudioInputChannels, maxAudioInputChannels,
                              minAudioOutputChannels, maxAudioOutputChannels,
                              false, // show MIDI input
                              (pluginHolder.processor.get() != nullptr && pluginHolder.processor->producesMidi()),
                              false, false),
             #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
              streamControls (owner.streamOutput, deviceManagerToUse, owner.settings.get()),
             #endif
              shouldMuteLabel  ({}, TRANS("Feedback Loop:")),
              shouldMuteButton (TRANS("Mute audio input"))
        {
            setOpaque (true);
            setLookAndFeel(&roomLookAndFeel);

            shouldMuteButton.setClickingTogglesState (true);
            shouldMuteButton.getToggleStateValue().referTo (owner.shouldMuteInput);

            addAndMakeVisible (deviceSelector);
           #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
            streamControls.setItemHeight(deviceSelector.getItemHeight());
            streamControls.onPreferredHeightChanged = [this] {
                if (getWidth() > 0)
                    resized();
            };
            addAndMakeVisible (streamControls);
           #endif
            automaticLatencyButton.setButtonText(TRANS("Automatic safe latency"));
            automaticLatencyButton.setToggleState(owner.automaticSafeLatency, dontSendNotification);
            automaticLatencyButton.setTooltip(TRANS("Tunes the audio-device buffer while idle. Peer jitter uses its own Auto or Manual setting."));
            automaticLatencyButton.onClick = [this] {
                owner.automaticSafeLatency = automaticLatencyButton.getToggleState();
                owner.deviceBufferCheckStarted = 0;
                owner.deviceBufferProbeDelay = 1000;
                owner.updateSafeLatencyCodec();
            };
            addAndMakeVisible(automaticLatencyButton);

            privacyHeaderLabel.setText(TRANS("Privacy"), dontSendNotification);
            addAndMakeVisible(privacyHeaderLabel);
            liveModeButton.setButtonText(TRANS("Live mode"));
            liveModeButton.setTitle(TRANS("Live mode"));
            liveModeButton.setTooltip(TRANS("Hide server addresses, IPs, ports and room codes"));
            if (auto* sono = dynamic_cast<SonobusAudioProcessor*>(owner.processor.get()))
                liveModeButton.setToggleState(sono->isLiveModeEnabled(), dontSendNotification);
            liveModeButton.onClick = [this] {
                if (auto* sono = dynamic_cast<SonobusAudioProcessor*>(owner.processor.get()))
                    sono->setLiveModeEnabled(liveModeButton.getToggleState());
            };
            addAndMakeVisible(liveModeButton);
            startTimerHz(4);

#if (JUCE_WINDOWS || JUCE_MAC)
            checkForUpdatesButton.setButtonText(TRANS("Automatically check for updates"));
            checkForUpdatesButton.setClickingTogglesState(true);
            checkForUpdatesButton.getToggleStateValue().referTo(owner.shouldCheckForNewVersion);
            checkForUpdatesButton.onClick = [this] { owner.saveAudioDeviceState(); };
            addAndMakeVisible(checkForUpdatesButton);
#endif

            if (auto* sono = dynamic_cast<SonobusAudioProcessor*>(owner.processor.get())) {
                sendFormatLabel.setText(TRANS("Send format"), dontSendNotification);
                sendFormat.setTitle(sendFormatLabel.getText());
                sendFormat.setTooltip(TRANS("Estimated audio bandwidth per channel, before network overhead. (*) Bass dropouts have been reported with this format."));
                for (int i = 0; i < sono->getNumberAudioCodecFormats(); ++i) {
                    SonobusAudioProcessor::AudioCodecFormatInfo format;
                    if (!sono->getAudioCodeFormatInfo(i, format))
                        continue;
                    auto label = format.name;
                    if (format.codec == SonobusAudioProcessor::CodecPCM)
                        label += " (" + String(RoomAudioFormat::bandwidthKbps(0, format.bitdepth, 48000.0), 0)
                            + " " + TRANS("kbps/ch") + " @ 48 kHz)";
                    if (format.hasBassDropoutRisk())
                        label += " (*)";
                    sendFormat.addItem(label, i + 1);
                }
                sendFormat.setSelectedId(sono->getDefaultAudioCodecFormat() + 1, dontSendNotification);
                sendFormat.onChange = [this, sono] {
                    const int index = sendFormat.getSelectedId() - 1;
                    if (index < 0)
                        return;
                    owner.explicitSendFormat = true;
                    owner.updateSafeLatencyCodec();
                    sono->setDefaultAudioCodecFormat(index);
                    sono->applyDefaultSendFormatToPeers();
                    if (owner.settings != nullptr)
                        owner.settings->setValue("explicitSendFormat", true);
                    owner.savePluginState();
                };
                addAndMakeVisible(sendFormatLabel);
                addAndMakeVisible(sendFormat);

                sendChannelsLabel.setText(TRANS("Send Channels"), dontSendNotification);
                sendChannels.setTitle(sendChannelsLabel.getText());
                sendChannels.setTooltip(TRANS("Mono and Stereo mix the inputs from your Input Mixer. Inputs with opposite polarity can cancel in Mono. Use one input, check polarity, or choose Send Stereo. Multichannel sends the inputs separately so listeners can mix them."));
                sendChannels.addItem(TRANS("Send Mono"), 2);
                sendChannels.addItem(TRANS("Send Stereo"), 3);
                sendChannels.addItem(TRANS("Send Multichannel"), 1);
                sendChannels.setSelectedId(sono->getSendChannels() + 1, dontSendNotification);
                sendChannels.onChange = [this, sono] {
                    const int mode = sendChannels.getSelectedId() - 1;
                    if (mode < 0)
                        return;
                    if (auto* param = sono->getValueTreeState().getParameter(SonobusAudioProcessor::paramSendChannels))
                        param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(mode)));
                    owner.savePluginState();
                };
                addAndMakeVisible(sendChannelsLabel);
                addAndMakeVisible(sendChannels);
            }

            if (owner.getProcessorHasPotentialFeedbackLoop())
            {
                addAndMakeVisible (shouldMuteButton);
                addAndMakeVisible (shouldMuteLabel);
                shouldMuteButton.setTitle(shouldMuteLabel.getText());
            }
        }

        int preferredDrawerHeightForWidth(int width) const override
        {
            const int effectiveWidth = width > 0 ? width : 400;
            const int itemHeight = deviceSelector.getItemHeight();
            roomdrawer::SettingsHeightSpec spec;
            spec.width = effectiveWidth;
            spec.itemHeight = itemHeight;
            spec.showSendFormat = sendFormat.isVisible();
            spec.showSendChannels = sendChannels.isVisible();
#if (JUCE_WINDOWS || JUCE_MAC)
            spec.showUpdateToggle = checkForUpdatesButton.isVisible();
#endif
#if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
            spec.showStreamControls = true;
            spec.streamHasActionRow = streamControls.hasVisibleActionRow();
            spec.streamHasCableHint = streamControls.hasVisibleCableHint();
#else
            spec.showStreamControls = false;
#endif
            spec.showFeedbackLoopMute = owner.getProcessorHasPotentialFeedbackLoop();
            spec.showPrivacyToggle = liveModeButton.isVisible();
            return roomdrawer::settingsPreferredHeight(spec);
        }

        void setPreferredDrawerHeightCallback(std::function<void(int)> callback) override
        {
            onPreferredHeightChanged = std::move(callback);
        }

        void paint (Graphics& g) override
        {
            g.fillAll (getLookAndFeel().findColour (ResizableWindow::backgroundColourId));
        }

        void timerCallback() override
        {
            if (auto* sono = dynamic_cast<SonobusAudioProcessor*>(owner.processor.get())) {
                const bool live = sono->isLiveModeEnabled();
                if (liveModeButton.getToggleState() != live)
                    liveModeButton.setToggleState(live, dontSendNotification);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds();
            const int width = r.getWidth();
            const int itemHeight = deviceSelector.getItemHeight();
            const bool stacked = roomdrawer::shouldStackSettingsRows(width);
            const int leftIndent = roomdrawer::settingsLeftIndent(width);
            const int labelHeight = roomdrawer::settingsStackedLabelHeight(itemHeight);

            if (stacked)
                automaticLatencyButton.setBounds(r.removeFromTop(itemHeight).reduced(8, 0));
            else
                automaticLatencyButton.setBounds(r.removeFromTop(itemHeight).withTrimmedLeft(leftIndent).reduced(8, 0));

            if (liveModeButton.isVisible()) {
                if (stacked) {
                    privacyHeaderLabel.setJustificationType(Justification::centredLeft);
                    privacyHeaderLabel.setBounds(r.removeFromTop(labelHeight).reduced(8, 0));
                    liveModeButton.setBounds(r.removeFromTop(itemHeight).reduced(8, 0));
                } else {
                    auto privacyRow = r.removeFromTop(itemHeight);
                    privacyHeaderLabel.setJustificationType(Justification::centredRight);
                    privacyHeaderLabel.setBounds(privacyRow.removeFromLeft(leftIndent).reduced(8, 0));
                    liveModeButton.setBounds(privacyRow.reduced(8, 0));
                    r.removeFromTop(itemHeight >> 1);
                }
            }

#if (JUCE_WINDOWS || JUCE_MAC)
            if (checkForUpdatesButton.isVisible()) {
                if (stacked)
                    checkForUpdatesButton.setBounds(r.removeFromTop(itemHeight).reduced(8, 0));
                else
                    checkForUpdatesButton.setBounds(
                        r.removeFromTop(itemHeight).withTrimmedLeft(leftIndent).reduced(8, 0));
            }
#endif

            auto layoutLabeledControl = [&](Label& lbl, Component& ctrl) {
                if (!ctrl.isVisible())
                    return;
                if (stacked) {
                    lbl.setJustificationType(Justification::centredLeft);
                    lbl.setBounds(r.removeFromTop(labelHeight).reduced(8, 0));
                    ctrl.setBounds(r.removeFromTop(itemHeight).reduced(8, 0));
                } else {
                    auto row = r.removeFromTop(itemHeight);
                    lbl.setJustificationType(Justification::centredRight);
                    lbl.setBounds(row.removeFromLeft(leftIndent).reduced(8, 0));
                    ctrl.setBounds(row.reduced(8, 0));
                }
            };

            layoutLabeledControl(sendFormatLabel, sendFormat);
            layoutLabeledControl(sendChannelsLabel, sendChannels);

#if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
            streamControls.setItemHeight(itemHeight);
            streamControls.setBounds(r.removeFromTop(streamControls.getPreferredHeight(width, itemHeight)));
#endif

            if (owner.getProcessorHasPotentialFeedbackLoop()) {
                if (stacked) {
                    shouldMuteLabel.setJustificationType(Justification::centredLeft);
                    shouldMuteLabel.setBounds(r.removeFromTop(labelHeight).reduced(8, 0));
                    shouldMuteButton.setBounds(r.removeFromTop(itemHeight).reduced(8, 0));
                } else {
                    auto extra = r.removeFromTop(itemHeight);
                    auto seperatorHeight = (itemHeight >> 1);
                    shouldMuteLabel.setJustificationType(Justification::centredRight);
                    shouldMuteLabel.setBounds(extra.removeFromLeft(leftIndent).reduced(8, 0));
                    shouldMuteButton.setBounds(extra.reduced(8, 0));
                    r.removeFromTop(seperatorHeight);
                }
            }

            deviceSelector.setBounds (r);

            if (width > 0 && onPreferredHeightChanged) {
                const int prefH = preferredDrawerHeightForWidth(width);
                if (prefH != lastReportedPreferredHeight) {
                    lastReportedPreferredHeight = prefH;
                    onPreferredHeightChanged(prefH);
                }
            }
        }

        ~SettingsComponent() override
        {
            stopTimer();
            setLookAndFeel(nullptr);
        }

    private:
        //==============================================================================
        // Dark-room look and feel shared with the room surface, so the audio
        // settings dialog no longer looks like a foreign control panel.
        roomstyle::RoomLookAndFeel roomLookAndFeel;
        StandalonePluginHolder& owner;
        AudioDeviceSelectorComponent deviceSelector;
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        roomstream::Controls streamControls;
       #endif
        Label shouldMuteLabel;
        ToggleButton shouldMuteButton;
        ToggleButton automaticLatencyButton;
#if (JUCE_WINDOWS || JUCE_MAC)
        ToggleButton checkForUpdatesButton;
#endif
        Label sendFormatLabel;
        ComboBox sendFormat;
        Label sendChannelsLabel;
        ComboBox sendChannels;
        Label privacyHeaderLabel;
        ToggleButton liveModeButton;
        std::function<void(int)> onPreferredHeightChanged;
        int lastReportedPreferredHeight = 0;

        //==============================================================================
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsComponent)
    };

    //==============================================================================
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           int numInputChannels,
                                           float* const* outputChannelData,
                                           int numOutputChannels,
                                           int numSamples,
                                           const AudioIODeviceCallbackContext& context) override
    {
        const bool inputMuted = shouldMuteInput.getValue();

        if (inputMuted)
        {
            emptyBuffer.clear();
            inputChannelData = emptyBuffer.getArrayOfReadPointers();
        }

       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        auto* sonoProcessor = dynamic_cast<SonobusAudioProcessor*> (processor.get());
        if (sonoProcessor != nullptr)
            sonoProcessor->beginStreamOutputBlock(streamOutput.isProducing());
#endif
        player.audioDeviceIOCallbackWithContext (inputChannelData, numInputChannels,
                                      outputChannelData, numOutputChannels, numSamples, context);
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        // SonoRoom: prefer the dedicated stream mix (main mix + self stream FX)
        // built by the processor; fall back to the raw device output otherwise.
        const bool pushedStreamMix = sonoProcessor != nullptr
            && sonoProcessor->consumeStreamMix(numSamples, [this, numSamples](auto channels) {
                streamOutput.push(channels, 2, numSamples);
            });
        if (! pushedStreamMix)
            streamOutput.push (outputChannelData, numOutputChannels, numSamples);
       #endif
    }

    void audioDeviceAboutToStart (AudioIODevice* device) override
    {
        emptyBuffer.setSize (device->getActiveInputChannels().countNumberOfSetBits(), device->getCurrentBufferSizeSamples());
        emptyBuffer.clear();

        if (auto* sonoProcessor = dynamic_cast<SonobusAudioProcessor*>(processor.get())) {
            const auto rate = device->getCurrentSampleRate();
            if (rate > 0.0)
                sonoProcessor->setDeviceLatencyMs(1000.0 * jmax(0, device->getInputLatencyInSamples()) / rate,
                                                  1000.0 * jmax(0, device->getOutputLatencyInSamples()) / rate);
        }
        player.audioDeviceAboutToStart (device);
        player.setMidiOutput (deviceManager.getDefaultMidiOutput());
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        streamOutput.sourceStarted(device);
#endif
    }

    void audioDeviceStopped() override
    {
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        streamOutput.sourceStopped();
       #endif
        player.setMidiOutput (nullptr);
        player.audioDeviceStopped();
        emptyBuffer.setSize (0, 0);
    }

    //==============================================================================
    void setupAudioDevices (bool enableAudioInput,
                            const String& preferredDefaultDeviceName,
                            const AudioDeviceManager::AudioDeviceSetup* preferredSetupOptions)
    {
        deviceManager.addAudioCallback (&maxSizeEnforcer);
        deviceManager.addMidiInputDeviceCallback({}, &player);

        reloadAudioDeviceState (enableAudioInput, preferredDefaultDeviceName, preferredSetupOptions);
    }

    void shutDownAudioDevices()
    {
        saveAudioDeviceState();

        deviceManager.removeMidiInputDeviceCallback({}, &player);
        deviceManager.removeAudioCallback (&maxSizeEnforcer);

    }

    void timerCallback() override
    {
        checkAudioWatchdog();
        updateDeviceBuffer();
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        streamOutput.service (deviceManager);
       #endif

        if (persistentSaveDirty.load (std::memory_order_acquire)
            && Time::currentTimeMillis() - persistentSaveDirtyAtMs.load (std::memory_order_acquire) >= 1200)
        {
            persistentSaveDirty.store (false, std::memory_order_release);
            savePluginStateAsync();
        }

        if (!autoOpenMidiDevices)
            return;
        auto newMidiDevices = MidiInput::getAvailableDevices();

        if (newMidiDevices != lastMidiDevices)
        {
            for (auto& oldDevice : lastMidiDevices)
                if (! newMidiDevices.contains (oldDevice))
                    deviceManager.setMidiInputDeviceEnabled(oldDevice.identifier, false);

            for (auto& newDevice : newMidiDevices)
                if (! lastMidiDevices.contains (newDevice))
                    deviceManager.setMidiInputDeviceEnabled(newDevice.identifier, true);

            lastMidiDevices = newMidiDevices;
        }
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StandalonePluginHolder)
};

//==============================================================================
/**
    A class that can be used to run a simple standalone application containing your filter.

    Just create one of these objects in your JUCEApplicationBase::initialise() method, and
    let it do its work. It will create your filter object using the same createPluginFilter() function
    that the other plugin wrappers use.

    @tags{Audio}
*/
class StandaloneFilterWindow : public DocumentWindow, public Button::Listener
{
public:
    //==============================================================================
    typedef StandalonePluginHolder::PluginInOuts PluginInOuts;

    //==============================================================================
    /** Creates a window with a given title and colour.
        The settings object can be a PropertySet that the class should use to
        store its settings (it can also be null). If takeOwnershipOfSettings is
        true, then the settings object will be owned and deleted by this object.
    */
    StandaloneFilterWindow(const String& title, Colour backgroundColour, PropertySet* settingsToUse,
                           bool takeOwnershipOfSettings, const String& preferredDefaultDeviceName = String(),
                           const AudioDeviceManager::AudioDeviceSetup* preferredSetupOptions = nullptr,
                           const Array<PluginInOuts>& constrainToConfiguration = {}, bool autoOpenMidiDevices = false)
        : DocumentWindow(title, backgroundColour, DocumentWindow::allButtons), optionsButton("Options")
    {
        setTitleBarButtonsRequired (DocumentWindow::minimiseButton | DocumentWindow::closeButton | DocumentWindow::maximiseButton, false);

        Component::addAndMakeVisible (optionsButton);
        optionsButton.addListener (this);
        optionsButton.setTriggeredOnMouseDown (true);
        setUsingNativeTitleBar(true);

        setResizable (true, false);

        pluginHolder.reset (new StandalonePluginHolder (settingsToUse, takeOwnershipOfSettings,
                                                        preferredDefaultDeviceName, preferredSetupOptions,
                                                        constrainToConfiguration, autoOpenMidiDevices));

        setContentOwned (new MainContentComponent (*this), true);

        if (auto* props = pluginHolder->settings.get())
        {
            const int x = props->getIntValue ("windowX", -100);
            const int y = props->getIntValue ("windowY", -100);
            const int w = props->getIntValue ("windowW", -100);
            const int h = props->getIntValue ("windowH", -100);

            if (x != -100 && y != -100) {
                if (w != -100 && h != -100) {
                    setBoundsConstrained ({ x, y, w, h });
                }
                else {
                    setBoundsConstrained ({ x, y, getWidth(), getHeight() });
                }
            }
            else {
                if (w != -100 && h != -100) {
                    centreWithSize (w, h);
                } else {
                    centreWithSize(getWidth(), getHeight());
                }
            }
        }
        else
        {
            centreWithSize (getWidth(), getHeight());
        }
    }

    ~StandaloneFilterWindow()
    {
        if (auto* props = pluginHolder->settings.get())
        {
            const auto boundsToSave = (pipModeActive && !savedBoundsBeforePiP.isEmpty())
                ? savedBoundsBeforePiP : getBounds();
            props->setValue ("windowX", boundsToSave.getX());
            props->setValue ("windowY", boundsToSave.getY());
            props->setValue ("windowW", boundsToSave.getWidth());
            props->setValue ("windowH", boundsToSave.getHeight());
        }

        pluginHolder->stopPlaying();
        clearContentComponent();
        pluginHolder = nullptr;
    }

    AudioProcessorEditor * getEditor() const {
        auto maincontent = dynamic_cast<MainContentComponent *>(getContentComponent());
        if (maincontent) {
            return maincontent->getEditor();
        }
        return nullptr;
    }

    //==============================================================================
    AudioProcessor* getAudioProcessor() const noexcept      { return pluginHolder->processor.get(); }
    AudioDeviceManager& getDeviceManager() const noexcept { return pluginHolder->deviceManager; }

    /** Deletes and re-creates the plugin, resetting it to its default state. */
    void resetToDefaultState()
    {
        pluginHolder->discardPendingPluginStateSaves();
        pluginHolder->stopPlaying();
        clearContentComponent();
        pluginHolder->deletePlugin();

        if (auto* props = pluginHolder->settings.get())
            props->removeValue ("filterState");

        pluginHolder->createPlugin();
        setContentOwned (new MainContentComponent (*this), true);
        pluginHolder->startPlaying();
    }

    //==============================================================================
    void closeButtonPressed() override
    {
        pluginHolder->savePluginState();

        JUCEApplicationBase::getInstance()->systemRequestedQuit();
    }

    void buttonClicked (Button*) override
    {
        PopupMenu m;
        m.addItem (1, TRANS("Audio/MIDI Settings..."));
        m.addSeparator();
        m.addItem (2, TRANS("Save current state..."));
        m.addItem (3, TRANS("Load a saved state..."));
        m.addSeparator();
        m.addItem (4, TRANS("Reset to default state"));

        m.showMenuAsync (PopupMenu::Options(),
                         ModalCallbackFunction::forComponent (menuCallback, this));
    }

    void handleMenuResult (int result)
    {
        switch (result)
        {
            case 1:  pluginHolder->showAudioSettingsDialog(this); break;
            case 2:  pluginHolder->askUserToSaveState(); break;
            case 3:  pluginHolder->askUserToLoadState(); break;
            case 4:  resetToDefaultState(); break;
            default: break;
        }
    }

    static void menuCallback (int result, StandaloneFilterWindow* button)
    {
        if (button != nullptr && result != 0)
            button->handleMenuResult (result);
    }

    void resized() override
    {
        DBG("resized: " << getWidth() << "  " << getHeight());

        DocumentWindow::resized();
        // if (getTitleBarHeight() <= 0) {
        //     optionsButton.setBounds (8, 6, 60, 34);
        // } else {
        optionsButton.setBounds(8, 6, 60, getTitleBarHeight() - 8);
        // }
    }

    virtual StandalonePluginHolder* getPluginHolder()    { return pluginHolder.get(); }

    void setPiPWindowMode(bool enabled, int /*pipWidth*/, int /*pipHeight*/)
    {
        if (enabled == pipModeActive)
            return;

        if (enabled) {
            savedBoundsBeforePiP = getBounds();
            pipModeActive = true;
            setVisible(false);
        } else {
            pipModeActive = false;
            setVisible(true);
            if (!savedBoundsBeforePiP.isEmpty())
                setBoundsConstrained(savedBoundsBeforePiP);
            toFront(true);
        }
    }

    std::unique_ptr<StandalonePluginHolder> pluginHolder;
    bool pipModeActive = false;
    Rectangle<int> savedBoundsBeforePiP;

private:
    //==============================================================================
    class MainContentComponent  : public Component,
                                  private Value::Listener,
                                  private Button::Listener,
                                  private ComponentListener
    {
    public:
        MainContentComponent(StandaloneFilterWindow& filterWindow)
            : owner(filterWindow), notification(this),
              editor(owner.getAudioProcessor()->hasEditor() ? owner.getAudioProcessor()->createEditorAndMakeActive()
                                                            : nullptr)
        {
            Value& inputMutedValue = owner.pluginHolder->getMuteInputValue();

            if (editor != nullptr)
            {
                // hack to allow editor to get devicemanager
                if (auto * sonoeditor = dynamic_cast<SonobusAudioProcessorEditor*>(editor.get())) {
                    sonoeditor->getAudioDeviceManager = [this]() { return &owner.getDeviceManager();  };
                    sonoeditor->showStandaloneAudioSettings = [this]() { owner.getPluginHolder()->showAudioSettingsDialog(&owner); };
                    sonoeditor->createStandaloneAudioSettingsComponent = [this]() -> std::unique_ptr<Component> {
                        // Full settings component: device selector plus send
                        // format, automatic latency, stream output controls
                        // and the feedback-loop mute.
                        return owner.getPluginHolder()->createSettingsComponent();
                    };
                    sonoeditor->setStandalonePiPMode = [safeWindow = Component::SafePointer<StandaloneFilterWindow>(
                                                            &owner)](bool enabled, int width, int height) {
                        if (auto* window = safeWindow.getComponent())
                            window->setPiPWindowMode(enabled, width, height);
                    };
                    sonoeditor->getShouldOverrideSampleRateValue = [this]() { return &(owner.pluginHolder->getShouldOverrideSampleRateValue()); };
                    sonoeditor->getAllowBluetoothInputValue = [this]() { return &(owner.pluginHolder->getAllowBluetoothInputValue()); };
                    sonoeditor->getShouldCheckForNewVersionValue = [this]() { return &(owner.pluginHolder->getShouldCheckForNewVersionValue()); };
                    sonoeditor->getRecentSetupFiles = [this]() { return &(owner.pluginHolder->getRecentSetupFiles()); };
                    sonoeditor->getLastRecentsFolder = [this]() { return &owner.pluginHolder->getLastRecentsFolder(); };
                }

                editor->addComponentListener (this);
                componentMovedOrResized (*editor, false, true);

                addAndMakeVisible (editor.get());
            }

            addChildComponent (notification);

            if (owner.pluginHolder->getProcessorHasPotentialFeedbackLoop())
            {
                inputMutedValue.addListener (this);
                shouldShowNotification = inputMutedValue.getValue();
            }

            inputMutedChanged (shouldShowNotification);
        }

        ~MainContentComponent()
        {
            if (editor != nullptr)
            {
                editor->removeComponentListener (this);
                owner.pluginHolder->processor->editorBeingDeleted (editor.get());
                editor = nullptr;
            }

            Value& inputMutedValue = owner.pluginHolder->getMuteInputValue();
            inputMutedValue.removeListener(this);
        }

        void resized() override
        {
            auto r = getLocalBounds();

            bool portrait = getWidth() < getHeight();
            bool tall = getHeight() > 500;
            if (portrait != isPortrait || isTall != tall) {
                isPortrait = portrait;
                isTall = tall;
            }

            float safetop=0.0f, safebottom=0.0f, safeleft=0.0f, saferight=0.0f;
            getSafeAreaInsets(getWindowHandle(), safetop, safebottom, safeleft, saferight);

            topInset = safetop;
            bottomInset = safebottom;
            leftInset = safeleft;
            rightInset = saferight;

            r.removeFromTop((int)safetop);
            r.removeFromBottom((int)safebottom);
            r.removeFromLeft((int)safeleft);
            r.removeFromRight((int)saferight);

            if (shouldShowNotification) {
                notification.setBounds(r.removeFromTop(NotificationArea::height));
                topInset += NotificationArea::height;
            }

            editor->setBounds (r);
        }

        AudioProcessorEditor * getEditor() const { return editor.get(); }

    private:
        bool isPortrait = false;
        bool isTall = false;

        //==============================================================================
        class NotificationArea : public Component
        {
        public:
            enum { height = 60 };

            NotificationArea(Button::Listener* settingsButtonListener)
                : notification("notification",
                               "Audio input is muted to avoid\nfeedback loop.\nHeadphones recommended!"),
                  settingsButton("Unmute Input")
            {
                setOpaque (true);

                notification.setColour (Label::textColourId, Colours::black);

                settingsButton.setColour (TextButton::textColourOffId, Colours::white);
                settingsButton.setColour (TextButton::buttonColourId, Colours::red);

                settingsButton.addListener (settingsButtonListener);

                addAndMakeVisible (notification);
                addAndMakeVisible (settingsButton);
            }

            void paint (Graphics& g) override
            {
                auto r = getLocalBounds();

                g.setColour (Colours::darkgoldenrod);
                g.fillRect (r.removeFromBottom (1));

                g.setColour (Colours::lightgoldenrodyellow);
                g.fillRect (r);
            }

            void resized() override
            {
                auto r = getLocalBounds().reduced (5);

                settingsButton.setBounds (r.removeFromRight (70));
                notification.setBounds (r);
            }
        private:
            Label notification;
            TextButton settingsButton;
        };

        //==============================================================================
        void inputMutedChanged (bool newInputMutedValue)
        {
            shouldShowNotification = newInputMutedValue;
            notification.setVisible (shouldShowNotification);

            setSize(editor->getWidth(), editor->getHeight() + (shouldShowNotification ? NotificationArea::height : 0));
        }

        void valueChanged (Value& value) override     { inputMutedChanged (value.getValue()); }
        void buttonClicked(Button*) override { owner.pluginHolder->getMuteInputValue().setValue(false); }

        //==============================================================================
        void componentMovedOrResized (Component&, bool, bool wasResized) override
        {
            if (wasResized && editor != nullptr)
                setSize (editor->getWidth() + leftInset + rightInset,
                         editor->getHeight() + topInset + bottomInset);
        }

        //==============================================================================
        StandaloneFilterWindow& owner;
        NotificationArea notification;
        std::unique_ptr<AudioProcessorEditor> editor;
        bool shouldShowNotification = false;

        int topInset = 0;
        int bottomInset = 0;
        int leftInset = 0;
        int rightInset = 0;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainContentComponent)
    };

    //==============================================================================
    TextButton optionsButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StandaloneFilterWindow)
};

inline StandalonePluginHolder* StandalonePluginHolder::getInstance()
{
#if JucePlugin_Build_Standalone
    if (PluginHostType::getPluginLoadedAs() == AudioProcessor::wrapperType_Standalone)
    {
        auto& desktop = Desktop::getInstance();
        const int numTopLevelWindows = desktop.getNumComponents();

        for (int i = 0; i < numTopLevelWindows; ++i)
            if (auto window = dynamic_cast<StandaloneFilterWindow*> (desktop.getComponent (i)))
                return window->getPluginHolder();
    }
#endif

    return nullptr;
}

} // namespace juce
