#pragma once

#include "RoomPluginPicker.h"
#include "RoomPluginScan.h"
#include "RoomSharedReverbSend.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

class SharedReverbWindow final : public juce::DocumentWindow
{
public:
    explicit SharedReverbWindow(const juce::String& title)
        : DocumentWindow(title, roomstyle::inkBg, closeButton)
    {
        setUsingNativeTitleBar(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

class SharedReverbView final : public juce::Component, private juce::Timer
{
public:
    explicit SharedReverbView(SonobusAudioProcessor& p) : processor(p)
    {
        setLookAndFeel(&roomLookAndFeel);
        status.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
        status.setColour(juce::Label::textColourId, roomstyle::textPrimary);
        detail.setFont(roomstyle::roomFont(12.5f));
        detail.setColour(juce::Label::textColourId, roomstyle::textMuted);
        mute.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        wetOnly.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        formats.addDefaultFormats();
        loadCachedPluginList();
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Open plugin editor"));
        enable.setButtonText(TRANS("Start hosting"));
        wetOnly.setButtonText(TRANS("Plugin is set to 100% wet"));
        level.setRange(0.0, 1.0, 0.01);
        level.setTextValueSuffix(TRANS(" wet level"));
        level.setValue(processor.sharedReverbLevel.get(), juce::dontSendNotification);
        level.setTextBoxStyle(juce::Slider::TextBoxRight, false, 105, 24);
        mute.setButtonText(TRANS("Hear shared reverb"));
        sendMute.setButtonText(TRANS("Mute shared reverb send"));
        sendMute.onClick = [this] { processor.setSharedReverbSendMuted(sendMute.getToggleState()); };
        for (auto* label : { &hostLevelLabel, &sendLevelLabel })
            label->setFont(roomstyle::roomFont(12.5f));
        mute.setToggleState(level.getValue() > 0.0, juce::dontSendNotification);
        mute.onClick = [this] {
            if (!mute.getToggleState()) {
                previousLevel = (float)level.getValue();
                level.setValue(0.0);
            } else if (level.getValue() == 0.0) {
                level.setValue(previousLevel > 0.0f ? previousLevel : 0.5f);
            }
        };
        level.onValueChange = [this] {
            processor.sharedReverbLevel = (float)level.getValue();
            mute.setToggleState(level.getValue() > 0.0, juce::dontSendNotification);
        };
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Load"));
        picker.onActivate = [this](const juce::PluginDescription& desc) { loadPlugin(desc); };
        scan.onClick = [this] { beginScan(); };
        edit.onClick = [this] { openEditor(); };
        enable.onClick = [this] {
            auto host = processor.getSharedReverbHost();
            processor.requestSharedReverb(host.isEmpty() && wetOnly.getToggleState());
        };
        if (auto* plugin = processor.getSharedReverbPlugin())
            picker.setSelectedIdentifier(plugin->getPluginDescription().createIdentifierString());
        for (auto* control : std::initializer_list<juce::Component*>{
                &status, &scan, &picker, &edit, &wetOnly, &enable, &sendMute, &hostLevelLabel,
                &hostMeter, &sendLevelLabel, &sendMeter, &mute, &level, &detail})
            addAndMakeVisible(control);
        addChildComponent(scanProgressBar);
        scanProgressBar.setPercentageDisplay(false);
        setSize(420, 380);
        updateControls();
        startTimerHz(8);
    }

    ~SharedReverbView() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        status.setBounds(area.removeFromTop(30));
        scan.setBounds(area.removeFromTop(32).reduced(2));
        picker.setBounds(area.removeFromTop(130));
        auto editorRow = area.removeFromTop(34);
        edit.setBounds(editorRow.removeFromLeft(166).reduced(2));
        wetOnly.setBounds(editorRow.reduced(2));
        enable.setBounds(area.removeFromTop(32).reduced(2));
        if (sendMute.isVisible()) {
            auto hostRow = area.removeFromTop(26);
            hostLevelLabel.setBounds(hostRow.removeFromLeft(162));
            hostMeter.setBounds(hostRow.reduced(2));
            auto sendRow = area.removeFromTop(26);
            sendLevelLabel.setBounds(sendRow.removeFromLeft(162));
            sendMeter.setBounds(sendRow.reduced(2));
            sendMute.setBounds(area.removeFromTop(32));
        }
        mute.setBounds(area.removeFromTop(32));
        level.setBounds(area.removeFromTop(34));
        auto detailRow = area.removeFromTop(38);
        if (scanProgressBar.isVisible()) {
            detail.setBounds(detailRow.removeFromTop(22));
            scanProgressBar.setBounds(detailRow.removeFromTop(12).reduced(2, 0));
        } else {
            detail.setBounds(detailRow);
        }
    }

private:
    void timerCallback() override
    {
        updateControls();
        if (!scanning)
            return;
        if (scanProcess) {
            if (scanProcess->running()) {
                showScanProgress(scanProcess->progress());
                return;
            }
            auto result = scanProcess->result();
            scanProcess->saveGuard();
            if (!result || !result->hasTagName("KNOWNPLUGINS")) {
                finishScan(TRANS("Plugin scan stopped unexpectedly. Try scanning again."));
                return;
            }
            known.recreateFromXml(*result);
        } else if (localScan) {
            if (localScan->step([this](const auto& progress) { showScanProgress(progress); }))
                return;
            roomplugins::removeMissingTypes(known, formats);
        }
        refreshPluginChoices();
        saveCachedPluginList();
        finishScan(descriptions.isEmpty() ? TRANS("No compatible plugins found.") : TRANS("Plugin scan complete."));
    }

    void showScanProgress(const roomplugins::Progress& progress)
    {
        scanProgress = progress.fraction;
        detail.setText(progress.name.isEmpty() ? TRANS("Finding installed plugins...")
                                               : TRANS("Scanning: ") + progress.name,
                       juce::dontSendNotification);
    }

    void finishScan(const juce::String& message)
    {
        scanProcess.reset();
        localScan.reset();
        scanning = false;
        scanProgressBar.setVisible(false);
        detail.setText(message, juce::dontSendNotification);
        resized();
        updateControls();
    }

    void loadCachedPluginList()
    {
        if (auto xml = juce::parseXML(roomplugins::cacheFile())) {
            known.recreateFromXml(*xml);
            roomplugins::removeMissingTypes(known, formats);
        }
        refreshPluginChoices();
    }

    void saveCachedPluginList()
    {
        const auto cacheFile = roomplugins::cacheFile();
        cacheFile.getParentDirectory().createDirectory();
        if (auto xml = known.createXml()) {
            xml->deleteAllChildElementsWithTagName("BLACKLISTED");
            xml->writeTo(cacheFile);
        }
    }

    void refreshPluginChoices()
    {
        known.sort(juce::KnownPluginList::sortAlphabetically, true);
        descriptions.clear();
        for (const auto& desc : known.getTypes())
            if (!desc.isInstrument)
                descriptions.add(desc);
        picker.setPlugins(descriptions);
    }

    void beginScan()
    {
        roomplugins::dataDirectory().createDirectory();
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        if (juce::JUCEApplicationBase::isStandaloneApp()) {
            scanProcess = std::make_unique<roomplugins::ScanProcess>();
            if (!scanProcess->start(known)) {
                finishScan(TRANS("Could not start the plugin scan."));
                return;
            }
        } else
       #endif
        {
            localScan = std::make_unique<roomplugins::Scan>(known, formats, roomplugins::scanGuardFile());
        }
        scanning = true;
        showScanProgress({});
        scanProgressBar.setVisible(true);
        resized();
        updateControls();
    }

    void loadPlugin(const juce::PluginDescription& description)
    {
        editor.reset();
        wetOnly.setToggleState(false, juce::dontSendNotification);
        loading = true;
        updateControls();
       #if JUCE_PLUGINHOST_LV2
        for (auto* format : formats.getFormats()) {
            if (auto* lv2 = dynamic_cast<juce::LV2PluginFormat*>(format)) {
                if (lv2->getName() == description.pluginFormatName && !lv2->doesPluginStillExist(description))
                    lv2->searchPathsForPlugins(lv2->getDefaultLocationsToSearch(), true, false);
                break;
            }
        }
       #endif
        auto safe = juce::Component::SafePointer<SharedReverbView>(this);
        formats.createPluginInstanceAsync(description, processor.getSampleRate(),
            processor.getCurrSamplesPerBlock(),
            [safe](std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error) {
                if (!safe)
                    return;
                safe->loading = false;
                const bool ok = instance && safe->processor.setSharedReverbPlugin(std::move(instance));
                if (ok)
                    if (auto* plugin = safe->processor.getSharedReverbPlugin())
                        safe->picker.setSelectedIdentifier(plugin->getPluginDescription().createIdentifierString());
                safe->detail.setText(ok ? TRANS("Set the plugin's output to 100% wet.")
                                        : error.isNotEmpty() ? error : TRANS("This slot requires a stereo effect."),
                                     juce::dontSendNotification);
                safe->updateControls();
            });
    }

    void openEditor()
    {
        if (editor) {
            editor->setVisible(true);
            editor->toFront(true);
        } else if (auto* plugin = processor.getSharedReverbPlugin()) {
            auto* content = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(*plugin);
            editor = std::make_unique<SharedReverbWindow>(plugin->getName());
            editor->setContentOwned(content, true);
            editor->centreWithSize(editor->getWidth(), editor->getHeight());
            editor->setVisible(true);
        }
    }

    void updateControls()
    {
        const auto host = processor.getSharedReverbHost();
        const bool hosting = host.isNotEmpty() && host == processor.getCurrentUsername();
        const bool available = processor.isSharedReverbAvailable();
        const bool free = host.isEmpty();
        const bool havePlugin = processor.getSharedReverbPlugin() != nullptr;
        status.setText(!available ? TRANS("Join a room on a shared-reverb-capable server.")
                                  : free ? TRANS("Shared reverb is available")
                                         : TRANS("Shared reverb host: ") + host,
                       juce::dontSendNotification);
        enable.setButtonText(hosting ? TRANS("Stop hosting") : TRANS("Start hosting"));
        enable.setEnabled(hosting || (available && free && havePlugin && !loading && wetOnly.getToggleState()));
        scan.setEnabled(free && !scanning && !loading);
        picker.setPickerEnabled(free && !scanning && !loading);
        edit.setEnabled((free || hosting) && havePlugin && !loading);
        wetOnly.setEnabled(free && havePlugin && !loading);
        const bool sendMuted = processor.isSharedReverbSendMuted();
        const bool micMuted = processor.getValueTreeState()
            .getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0.0f;
        sendMute.setToggleState(sendMuted, juce::dontSendNotification);
        hostLevelLabel.setText(micMuted ? TRANS("Host send (muted)") : TRANS("Host send"), juce::dontSendNotification);
        sendLevelLabel.setText(TRANS("Shared reverb send"), juce::dontSendNotification);
        const int sendChannels = processor.getSendChannels();
        const int hostChannels = roomsharedreverb::hostMeterChannelCount(
            sendChannels > 0 ? sendChannels : processor.getActiveSendChannelCount());
        hostMeter.setFixedNumChannels(juce::jmax(1, hostChannels));
        const bool showHostLevel = hosting && !micMuted && hostChannels > 0;
        const bool showSendLevel = hosting && !sendMuted;
        if (hostMeterActive != showHostLevel) {
            hostMeterActive = showHostLevel;
            hostMeter.setMeterSource(hostMeterActive ? &processor.getSharedReverbHostMeterSource() : nullptr);
        }
        if (sendMeterActive != showSendLevel) {
            sendMeterActive = showSendLevel;
            sendMeter.setMeterSource(sendMeterActive ? &processor.getSharedReverbSendMeterSource() : nullptr);
        }
        for (auto* control : std::initializer_list<juce::Component*>{
                &sendMute, &hostLevelLabel, &hostMeter, &sendLevelLabel, &sendMeter})
            control->setVisible(hosting);
        setSize(420, hosting ? 464 : 380);
        if (scanning && !free && !hosting)
            finishScan(TRANS("Plugin scan stopped because another player started hosting."));
        if (!free && !hosting)
            editor.reset();
    }

    roomstyle::RoomLookAndFeel roomLookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Label status, detail, hostLevelLabel, sendLevelLabel;
    juce::TextButton scan, edit, enable;
    juce::ToggleButton wetOnly, mute, sendMute;
    inline static const auto meterFlags = foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal;
    foleys::LevelMeter hostMeter { meterFlags }, sendMeter { meterFlags };
    juce::Slider level;
    roomplugins::PluginPicker picker;
    double scanProgress = -1.0;
    juce::ProgressBar scanProgressBar { scanProgress };
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> descriptions;
    std::unique_ptr<roomplugins::Scan> localScan;
    std::unique_ptr<roomplugins::ScanProcess> scanProcess;
    std::unique_ptr<SharedReverbWindow> editor;
    bool scanning = false, loading = false;
    bool hostMeterActive = false, sendMeterActive = false;
    float previousLevel = 0.5f;
};
