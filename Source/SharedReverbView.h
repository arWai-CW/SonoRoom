#pragma once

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
        scanGuard = getPluginScanGuardFile();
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
        choices.setTextWhenNothingSelected(TRANS("Choose a reverb plugin"));
        choices.onChange = [this] { loadSelection(); };
        scan.onClick = [this] { beginScan(); };
        edit.onClick = [this] { openEditor(); };
        enable.onClick = [this] {
            auto host = processor.getSharedReverbHost();
            processor.requestSharedReverb(host.isEmpty() && wetOnly.getToggleState());
        };
        if (auto* plugin = processor.getSharedReverbPlugin())
            choices.setTextWhenNothingSelected(plugin->getName());
        for (auto* control : std::initializer_list<juce::Component*>{
                &status, &scan, &choices, &edit, &wetOnly, &enable, &sendMute, &hostLevelLabel,
                &hostMeter, &sendLevelLabel, &sendMeter, &mute, &level, &detail})
            addAndMakeVisible(control);
        setSize(420, 276);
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
        auto pluginRow = area.removeFromTop(32);
        scan.setBounds(pluginRow.removeFromLeft(166).reduced(2));
        choices.setBounds(pluginRow.reduced(2));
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
        detail.setBounds(area.removeFromTop(38));
    }

private:
    void timerCallback() override
    {
        updateControls();
        if (!scanning)
            return;
        if (!scanner && nextFormat < formats.getNumFormats()) {
            auto* format = formats.getFormat(nextFormat++);
            scanner = std::make_unique<juce::PluginDirectoryScanner>(
                known, *format, format->getDefaultLocationsToSearch(), true, scanGuard);
        }
        juce::String name;
        if (scanner && scanner->scanNextFile(true, name)) {
            detail.setText(TRANS("Scanning: ") + name, juce::dontSendNotification);
            return;
        }
        scanner.reset();
        if (nextFormat < formats.getNumFormats())
            return;
        scanning = false;
        removeMissingPluginTypes();
        refreshPluginChoices();
        saveCachedPluginList();
        detail.setText(choices.getNumItems() == 0 ? TRANS("No compatible plugins found.") : juce::String(),
                       juce::dontSendNotification);
    }

    static juce::File getPluginScanGuardFile()
    {
        return getPluginScanDirectory().getChildFile("shared-reverb-scan.txt");
    }

    static juce::File getPluginListCacheFile()
    {
        return getPluginScanDirectory().getChildFile("shared-reverb-plugins.xml");
    }

    static juce::File getPluginScanDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("SonoRoom");
    }

    void loadCachedPluginList()
    {
        if (auto xml = juce::parseXML(getPluginListCacheFile())) {
            known.recreateFromXml(*xml);
            removeMissingPluginTypes();
        }
        refreshPluginChoices();
    }

    void saveCachedPluginList()
    {
        const auto cacheFile = getPluginListCacheFile();
        cacheFile.getParentDirectory().createDirectory();
        if (auto xml = known.createXml()) {
            juce::TemporaryFile temporary(cacheFile);
            if (auto out = std::unique_ptr<juce::FileOutputStream>(temporary.getFile().createOutputStream())) {
                xml->writeTo(*out);
                out.reset();
                temporary.overwriteTargetFileWithTemporary();
            }
        }
    }

    void removeMissingPluginTypes()
    {
        for (const auto& desc : known.getTypes()) {
            for (int i = 0; i < formats.getNumFormats(); ++i) {
                auto* format = formats.getFormat(i);
                if (format->getName() != desc.pluginFormatName)
                    continue;
                if (!format->doesPluginStillExist(desc))
                    known.removeType(desc);
                break;
            }
        }
    }

    void refreshPluginChoices()
    {
        descriptions = known.getTypes();
        choices.clear(juce::dontSendNotification);
        int id = 0;
        for (const auto& desc : descriptions) {
            ++id;
            if (!desc.isInstrument)
                choices.addItem(desc.name + " (" + desc.pluginFormatName + ")", id);
        }
    }

    void beginScan()
    {
        scanGuard = getPluginScanGuardFile();
        scanGuard.getParentDirectory().createDirectory();
        juce::PluginDirectoryScanner::applyBlacklistingsFromDeadMansPedal(known, scanGuard);
        scanning = true;
        nextFormat = 0;
        updateControls();
    }

    void loadSelection()
    {
        const auto id = choices.getSelectedId();
        if (id <= 0 || id > descriptions.size())
            return;
        editor.reset();
        wetOnly.setToggleState(false, juce::dontSendNotification);
        loading = true;
        updateControls();
        auto safe = juce::Component::SafePointer<SharedReverbView>(this);
        formats.createPluginInstanceAsync(descriptions.getReference(id - 1), processor.getSampleRate(),
            processor.getCurrSamplesPerBlock(),
            [safe](std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error) {
                if (!safe)
                    return;
                safe->loading = false;
                const bool ok = instance && safe->processor.setSharedReverbPlugin(std::move(instance));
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
        choices.setEnabled(free && !scanning && !loading);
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
        setSize(420, hosting ? 360 : 276);
        if (scanning && !free && !hosting) {
            scanner.reset();
            scanning = false;
        }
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
    juce::ComboBox choices;
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> descriptions;
    juce::File scanGuard;
    std::unique_ptr<juce::PluginDirectoryScanner> scanner;
    std::unique_ptr<SharedReverbWindow> editor;
    int nextFormat = 0;
    bool scanning = false, loading = false;
    bool hostMeterActive = false, sendMeterActive = false;
    float previousLevel = 0.5f;
};
