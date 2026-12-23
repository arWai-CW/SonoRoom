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
        sendMute.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        preFaderSend.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        wetOnly.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        formats.addDefaultFormats();
        loadCachedPluginList();
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Open plugin editor"));
        enable.setButtonText(TRANS("Start hosting"));
        wetOnly.setButtonText(TRANS("Plugin is set to 100% wet"));
        wetOnly.setToggleState(processor.isSharedReverbWetOnlyConfirmed(), juce::dontSendNotification);
        wetOnly.onClick = [this] {
            processor.setSharedReverbWetOnlyConfirmed(wetOnly.getToggleState());
            updateControls();
        };
        level.setRange(0.0, 1.0, 0.01);
        level.textFromValueFunction = [](double v) {
            return juce::String(juce::roundToInt(v * 100.0)) + "%";
        };
        level.valueFromTextFunction = [](const juce::String& text) {
            const double parsed = text.retainCharacters("0123456789.").getDoubleValue();
            return juce::jlimit(0.0, 1.0, parsed > 1.0 ? parsed / 100.0 : parsed);
        };
        level.setValue(processor.sharedReverbLevel.get(), juce::dontSendNotification);
        level.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 24);
        level.setTooltip(TRANS("Shared reverb wet level"));
        mute.setButtonText(TRANS("Hear shared reverb"));
        sendMute.setButtonText(TRANS("Mute shared reverb send"));
        sendMute.onClick = [this] { processor.setSharedReverbSendMuted(sendMute.getToggleState()); };
        preFaderSend.setButtonText(TRANS("Pre-fader send (default)"));
        preFaderSend.setTooltip(TRANS("Send room audio to shared reverb before channel faders"));
        preFaderSend.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
        preFaderSend.onClick = [this] { processor.setSharedReverbPreFader(preFaderSend.getToggleState()); };
        for (auto* label : { &hostLevelLabel, &sendLevelLabel }) {
            label->setFont(roomstyle::roomFont(12.5f));
            label->setColour(juce::Label::textColourId, roomstyle::textSecondary);
        }
        mute.setToggleState(processor.isSharedReverbHearEnabled(), juce::dontSendNotification);
        mute.onClick = [this] {
            processor.setSharedReverbHearEnabled(mute.getToggleState());
            level.setAlpha(mute.getToggleState() ? 1.0f : 0.5f);
        };
        level.onValueChange = [this] {
            processor.sharedReverbLevel = (float)level.getValue();
        };
        level.setAlpha(processor.isSharedReverbHearEnabled() ? 1.0f : 0.5f);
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
        if (auto* plugin = processor.getSharedReverbPlugin()) {
            lastPluginId = plugin->getPluginDescription().createIdentifierString();
            picker.setSelectedIdentifier(lastPluginId);
        }
        for (auto* control : std::initializer_list<juce::Component*>{
                &status, &scan, &picker, &edit, &wetOnly, &enable, &sendMute, &preFaderSend, &hostLevelLabel,
                &hostMeter, &sendLevelLabel, &sendMeter, &mute, &level, &detail})
            addAndMakeVisible(control);
        addChildComponent(scanProgressBar);
        scanProgressBar.setPercentageDisplay(false);
        setSize(420, getPreferredHeight());
        updateControls();
        startTimerHz(8);
    }

    ~SharedReverbView() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    std::function<void(int)> onPreferredHeightChanged;

    // Embedded mode is used when the view is hosted inside the room surface's
    // side drawer instead of a floating window: the parent controls the width
    // (and scrolls vertically), so updateControls() must not resize the view.
    void setEmbedded(bool shouldBeEmbedded)
    {
        embedded = shouldBeEmbedded;
        // Immediately report the exact content height so the hosting
        // SideDrawer viewport never starts with a stale/wrong scroll extent.
        if (embedded && onPreferredHeightChanged)
            onPreferredHeightChanged(getPreferredHeight());
    }

    // Single source of truth for the vertical layout. resized() walks the
    // exact same cursor math, so the preferred height can never disagree
    // with the painted layout and bottom controls never collapse to 0px.
    struct LayoutMetrics
    {
        static constexpr int marginX = 14;
        static constexpr int marginTop = 12;
        static constexpr int marginBottom = 14;
        static constexpr int statusH = 28, gapAfterStatus = 6;
        static constexpr int scanH = 32, gapAfterScan = 8;
        static constexpr int pickerH = 138, gapAfterPicker = 8;
        static constexpr int editorRowH = 34, gapAfterEditorRow = 6;
        static constexpr int enableH = 34, gapAfterEnable = 10;
        static constexpr int divider1PadBefore = 0, divider1PadAfter = 10;
        static constexpr int meterRowH = 26, meterGap = 4;
        static constexpr int sendMuteH = 28, gapAfterSendMute = 4;
        static constexpr int preFaderH = 28, gapAfterPreFader = 10;
        static constexpr int divider2PadAfter = 10;
        static constexpr int muteH = 28, gapAfterMute = 6;
        static constexpr int levelH = 30, gapAfterLevel = 8;
        static constexpr int detailH = 38;
    };

    int getPreferredHeight() const
    {
        using M = LayoutMetrics;
        const bool hosting = processor.getSharedReverbHost().isNotEmpty()
            && processor.getSharedReverbHost() == processor.getCurrentUsername();
        int h = M::marginTop;
        h += M::statusH + M::gapAfterStatus;
        h += M::scanH + M::gapAfterScan;
        h += M::pickerH + M::gapAfterPicker;
        h += M::editorRowH + M::gapAfterEditorRow;
        h += M::enableH + M::gapAfterEnable;
        h += M::divider1PadBefore + 1 + M::divider1PadAfter; // divider hairline + padding
        if (hosting) {
            h += M::meterRowH + M::meterGap;   // host meter row
            h += M::meterRowH + M::meterGap;   // send meter row
            h += M::sendMuteH + M::gapAfterSendMute;
            h += M::preFaderH + M::gapAfterPreFader;
            h += 1 + M::divider2PadAfter;      // divider hairline + padding
        }
        h += M::muteH + M::gapAfterMute;
        h += M::levelH + M::gapAfterLevel;
        h += M::detailH + M::marginBottom;
        return h;
    }

    // Re-applies static localized strings after a live language change.
    // Dynamic status/detail text is refreshed continuously by updateControls().
    void refreshLocalizedText()
    {
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Open plugin editor"));
        wetOnly.setButtonText(TRANS("Plugin is set to 100% wet"));
        level.setTooltip(TRANS("Shared reverb wet level"));
        mute.setButtonText(TRANS("Hear shared reverb"));
        sendMute.setButtonText(TRANS("Mute shared reverb send"));
        preFaderSend.setButtonText(TRANS("Pre-fader send (default)"));
        preFaderSend.setTooltip(TRANS("Send room audio to shared reverb before channel faders"));
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Load"));
        updateControls();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
        g.setColour(juce::Colour(0x18ffffff));
        if (sectionDivider1Y > 0)
            g.fillRect(14, sectionDivider1Y, getWidth() - 28, 1);
        if (sectionDivider2Y > 0)
            g.fillRect(14, sectionDivider2Y, getWidth() - 28, 1);
    }

    // Cursor-based vertical layout: every row gets its full height straight
    // from LayoutMetrics regardless of the component's actual height, so
    // bottom controls (Hear / wet level / detail) can never collapse to 0px
    // or overlap when the drawer is shorter than the content.
    void resized() override
    {
        using M = LayoutMetrics;
        const int w = juce::jmax(120, getWidth() - 2 * M::marginX);
        const int x = M::marginX;
        int y = M::marginTop;
        auto row = [&](int h) {
            auto r = juce::Rectangle<int>(x, y, w, h);
            y += h;
            return r;
        };

        status.setBounds(row(M::statusH));
        y += M::gapAfterStatus;
        scan.setBounds(row(M::scanH));
        y += M::gapAfterScan;
        picker.setBounds(row(M::pickerH));
        y += M::gapAfterPicker;
        auto editorRow = row(M::editorRowH);
        edit.setBounds(editorRow.removeFromLeft(juce::jmin(168, editorRow.getWidth() / 2)).reduced(0, 1));
        editorRow.removeFromLeft(8);
        wetOnly.setBounds(editorRow);
        y += M::gapAfterEditorRow;
        enable.setBounds(row(M::enableH));
        y += M::gapAfterEnable;

        sectionDivider1Y = y;
        y += 1 + M::divider1PadAfter;

        if (sendMute.isVisible()) {
            // meter rows: label width proportional to available width so the
            // meter never collapses or overlaps at narrow (~360-400px) drawers
            const int labelW = juce::jmin(130, juce::jmax(88, (int)(w * 0.42f)));

            auto hostRow = row(M::meterRowH);
            hostLevelLabel.setBounds(hostRow.removeFromLeft(labelW));
            hostRow.removeFromLeft(8);
            hostMeter.setBounds(hostRow.withSizeKeepingCentre(juce::jmax(40, hostRow.getWidth()), 16));
            y += M::meterGap;

            auto sendRow = row(M::meterRowH);
            sendLevelLabel.setBounds(sendRow.removeFromLeft(labelW));
            sendRow.removeFromLeft(8);
            sendMeter.setBounds(sendRow.withSizeKeepingCentre(juce::jmax(40, sendRow.getWidth()), 16));
            y += M::meterGap;

            sendMute.setBounds(row(M::sendMuteH));
            y += M::gapAfterSendMute;

            preFaderSend.setBounds(row(M::preFaderH));
            y += M::gapAfterPreFader;

            sectionDivider2Y = y;
            y += 1 + M::divider2PadAfter;
        } else {
            hostMeter.setBounds({});
            sendMeter.setBounds({});
            sectionDivider2Y = 0;
        }

        mute.setBounds(row(M::muteH));
        y += M::gapAfterMute;
        level.setBounds(row(M::levelH));
        y += M::gapAfterLevel;

        auto detailRow = row(M::detailH);
        if (scanProgressBar.isVisible()) {
            detail.setBounds(detailRow.removeFromTop(20));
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

    void forceUpdateControls() { updateControls(); }

    void loadPlugin(const juce::PluginDescription& description)
    {
        processor.setSharedReverbWetOnlyConfirmed(false);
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
                if (ok) {
                    if (auto* plugin = safe->processor.getSharedReverbPlugin()) {
                        safe->lastPluginId = plugin->getPluginDescription().createIdentifierString();
                        safe->picker.setSelectedIdentifier(safe->lastPluginId);
                    }
                }
                safe->detail.setText(ok ? TRANS("Set the plugin's output to 100% wet.")
                                        : error.isNotEmpty() ? error : TRANS("This slot requires a stereo effect."),
                                     juce::dontSendNotification);
                safe->updateControls();
            });
    }

    void openEditor()
    {
        processor.showSharedReverbPluginEditor([](auto& plugin) {
            auto* content = plugin.hasEditor() ? plugin.createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(plugin);
            auto editor = std::make_unique<SharedReverbWindow>(plugin.getName());
            editor->setContentOwned(content, true);
            editor->centreWithSize(editor->getWidth(), editor->getHeight());
            return editor;
        });
    }

    void updateControls()
    {
        const auto host = processor.getSharedReverbHost();
        const bool hosting = host.isNotEmpty() && host == processor.getCurrentUsername();
        const bool available = processor.isSharedReverbAvailable();
        const bool free = host.isEmpty();
        const auto* currentPlugin = processor.getSharedReverbPlugin();
        const bool havePlugin = currentPlugin != nullptr;
        const bool restoring = processor.isSharedReverbPluginRestoring();
        const bool busy = loading || restoring;
        if (havePlugin) {
            const auto currentId = currentPlugin->getPluginDescription().createIdentifierString();
            if (currentId != lastPluginId) {
                lastPluginId = currentId;
                picker.setSelectedIdentifier(lastPluginId);
                if (detail.getText() == TRANS(juce::String::fromUTF8("Restoring saved reverb plugin\xE2\x80\xA6")))
                    detail.setText({}, juce::dontSendNotification);
            }
        } else if (restoring) {
            detail.setText(TRANS(juce::String::fromUTF8("Restoring saved reverb plugin\xE2\x80\xA6")), juce::dontSendNotification);
        }
        const bool wetConfirmed = processor.isSharedReverbWetOnlyConfirmed();
        if (wetOnly.getToggleState() != wetConfirmed)
            wetOnly.setToggleState(wetConfirmed, juce::dontSendNotification);
        status.setText(!available ? TRANS("Join a room on a shared-reverb-capable server.")
                                  : free ? TRANS("Shared reverb is available")
                                         : TRANS("Shared reverb host: ") + host,
                       juce::dontSendNotification);
        enable.setButtonText(hosting ? TRANS("Stop hosting") : TRANS("Start hosting"));
        enable.setEnabled(hosting || (available && free && havePlugin && !busy && wetOnly.getToggleState()));
        scan.setEnabled(free && !scanning && !busy);
        picker.setPickerEnabled(free && !scanning && !busy);
        edit.setEnabled((free || hosting) && havePlugin && !busy);
        wetOnly.setEnabled(free && havePlugin && !busy);
        const bool sendMuted = processor.isSharedReverbSendMuted();
        const bool micMuted = processor.getValueTreeState()
            .getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0.0f;
        sendMute.setToggleState(sendMuted, juce::dontSendNotification);
        preFaderSend.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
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
        const bool hearEnabled = processor.isSharedReverbHearEnabled();
        if (mute.getToggleState() != hearEnabled)
            mute.setToggleState(hearEnabled, juce::dontSendNotification);
        level.setAlpha(hearEnabled ? 1.0f : 0.5f);
        const float currentLevel = processor.sharedReverbLevel.get();
        if (!level.isMouseButtonDown() && std::abs((float)level.getValue() - currentLevel) > 0.004f)
            level.setValue(currentLevel, juce::dontSendNotification);

        const bool hostingChanged = (hosting != lastHosting);
        lastHosting = hosting;
        for (auto* control : std::initializer_list<juce::Component*>{
                &sendMute, &preFaderSend, &hostLevelLabel, &hostMeter, &sendLevelLabel, &sendMeter})
            control->setVisible(hosting);
        if (hostingChanged) {
            if (embedded) {
                if (onPreferredHeightChanged)
                    onPreferredHeightChanged(getPreferredHeight());
                resized();
                repaint();
            } else {
                setSize(420, getPreferredHeight());
            }
        } else if (!embedded && getHeight() != getPreferredHeight()) {
            setSize(420, getPreferredHeight());
        }
        if (scanning && !free && !hosting)
            finishScan(TRANS("Plugin scan stopped because another player started hosting."));
        if (!free && !hosting)
            processor.closeSharedReverbPluginEditor();
    }

    roomstyle::RoomLookAndFeel roomLookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Label status, detail, hostLevelLabel, sendLevelLabel;
    juce::TextButton scan, edit, enable;
    juce::ToggleButton wetOnly, mute, sendMute, preFaderSend;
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
    bool scanning = false, loading = false;
    bool embedded = false;
    bool lastHosting = false;
    bool hostMeterActive = false, sendMeterActive = false;
    juce::String lastPluginId;
    int sectionDivider1Y = 0, sectionDivider2Y = 0;
};
