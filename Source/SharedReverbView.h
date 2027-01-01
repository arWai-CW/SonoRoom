#pragma once

#include "RoomPluginPicker.h"
#include "RoomPluginScan.h"
#include "RoomPluginScanController.h"
#include "RoomSharedReverbSend.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

class SharedReverbWindow final : public juce::DocumentWindow
{
public:
    explicit SharedReverbWindow(const juce::String& title, std::function<void()> onClosedIn = {})
        : DocumentWindow(title, roomstyle::inkBg, closeButton), onClosed(std::move(onClosedIn))
    {
        setUsingNativeTitleBar(true);
    }

    void closeButtonPressed() override
    {
        setVisible(false);
        if (onClosed)
            onClosed();
    }

private:
    std::function<void()> onClosed;
};

class SharedReverbView final : public juce::Component, private juce::Timer
{
public:
    explicit SharedReverbView(SonobusAudioProcessor& p) : processor(p)
    {
        setLookAndFeel(&roomLookAndFeel);
        status.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
        status.setColour(juce::Label::textColourId, roomstyle::textPrimary);
        pluginSummary.setFont(roomstyle::roomFont(12.0f));
        pluginSummary.setColour(juce::Label::textColourId, roomstyle::textSecondary);
        pluginSummary.setJustificationType(juce::Justification::centredLeft);
        pluginSummary.setMinimumHorizontalScale(0.85f);
        detail.setFont(roomstyle::roomFont(12.0f));
        detail.setColour(juce::Label::textColourId, roomstyle::textMuted);
        mute.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        sendMute.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        preFaderSend.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        wetOnly.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);
        bypassButton.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);

        juce::addDefaultFormatsToManager(formats);
        loadCachedPluginList();

        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Open plugin editor"));
        removeButton.setButtonText(TRANS("Remove"));
        removeButton.setTooltip(TRANS("Remove Plugin"));
        bypassButton.setButtonText(TRANS("Bypass"));
        enable.setButtonText(TRANS("Start hosting"));
        wetOnly.setButtonText(TRANS("Plugin is set to 100% wet"));
        wetOnly.setToggleState(processor.isSharedReverbWetOnlyConfirmed(), juce::dontSendNotification);
        wetOnly.onClick = [this] {
            processor.setSharedReverbWetOnlyConfirmed(wetOnly.getToggleState());
            updateControls();
        };
        bypassButton.setToggleState(processor.isSharedReverbBypassed(), juce::dontSendNotification);
        bypassButton.onClick = [this] {
            processor.setSharedReverbBypassed(bypassButton.getToggleState());
            updateControls();
        };
        removeButton.onClick = [this] {
            processor.clearSharedReverbPlugin();
            lastPluginId.clear();
            picker.setSelectedIdentifier({});
            detail.setText({}, juce::dontSendNotification);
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
        preFaderSend.setButtonText(TRANS("Pre-fader send"));
        preFaderSend.setTooltip(TRANS("Send room audio to shared reverb before channel faders (default: post-fader)"));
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
        if (processor.hasSharedReverbPlugin()) {
            lastPluginId = processor.getSharedReverbPluginIdentifier();
            picker.setSelectedIdentifier(lastPluginId);
        }
        for (auto* control : std::initializer_list<juce::Component*>{
                &status, &pluginSummary, &scan, &picker, &edit, &removeButton, &bypassButton, &wetOnly,
                &enable, &sendMute, &preFaderSend, &hostLevelLabel, &hostMeter, &sendLevelLabel,
                &sendMeter, &mute, &level, &detail })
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
        static constexpr int statusH = 26, gapAfterStatus = 4;
        static constexpr int pillH = 26, gapAfterPill = 6;
        static constexpr int scanH = 30, gapAfterScan = 8;
        static constexpr int pickerH = 136, gapAfterPicker = 8;
        static constexpr int actionRowH = 30, gapAfterActionRow = 6;
        static constexpr int wetRowH = 26, gapAfterWetRow = 6;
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
        h += M::pillH + M::gapAfterPill;
        h += M::scanH + M::gapAfterScan;
        h += M::pickerH + M::gapAfterPicker;
        h += M::actionRowH + M::gapAfterActionRow;
        h += M::wetRowH + M::gapAfterWetRow;
        h += M::enableH + M::gapAfterEnable;
        h += M::divider1PadBefore + 1 + M::divider1PadAfter;
        if (hosting) {
            h += M::meterRowH + M::meterGap;
            h += M::meterRowH + M::meterGap;
            h += M::sendMuteH + M::gapAfterSendMute;
            h += M::preFaderH + M::gapAfterPreFader;
            h += 1 + M::divider2PadAfter;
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
        removeButton.setButtonText(TRANS("Remove"));
        removeButton.setTooltip(TRANS("Remove Plugin"));
        bypassButton.setButtonText(TRANS("Bypass"));
        wetOnly.setButtonText(TRANS("Plugin is set to 100% wet"));
        level.setTooltip(TRANS("Shared reverb wet level"));
        mute.setButtonText(TRANS("Hear shared reverb"));
        sendMute.setButtonText(TRANS("Mute shared reverb send"));
        preFaderSend.setButtonText(TRANS("Pre-fader send"));
        preFaderSend.setTooltip(TRANS("Send room audio to shared reverb before channel faders (default: post-fader)"));
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Load"));
        updateControls();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
        if (!pluginPillBounds.isEmpty()) {
            const auto pill = pluginPillBounds.toFloat().reduced(0.5f);
            g.setColour(roomstyle::surface);
            g.fillRoundedRectangle(pill, 5.0f);
            const bool latencyActive = pillHasPlugin && !pillBypassed && latencyTier > 0;
            const auto latencyAccent = latencyTier >= 2 ? roomstyle::latencyHigh : roomstyle::latencyWarn;
            g.setColour(pillHasPlugin
                            ? (latencyActive ? latencyAccent
                                             : (pillBypassed ? roomstyle::edge : roomstyle::violetAccent.withAlpha(0.55f)))
                            : roomstyle::edge);
            g.drawRoundedRectangle(pill, 5.0f, latencyActive ? 1.5f : 1.0f);
            if (latencyActive) {
                g.setColour(latencyAccent);
                g.fillRoundedRectangle(pill.getX() + 1.0f, pill.getY() + 3.0f, 3.0f, pill.getHeight() - 6.0f, 1.5f);
                if (!pluginLatencyBadgeBounds.isEmpty()) {
                    auto badge = pluginLatencyBadgeBounds.toFloat();
                    g.setColour(latencyAccent);
                    g.fillRoundedRectangle(badge, badge.getHeight() * 0.5f);
                    const float ix = badge.getX() + 9.0f;
                    const float iy = badge.getCentreY();
                    g.setColour(roomstyle::latencyBadgeText);
                    if (latencyTier >= 2) {
                        juce::Path tri;
                        tri.addTriangle(ix, iy - 4.5f, ix - 4.5f, iy + 3.5f, ix + 4.5f, iy + 3.5f);
                        g.strokePath(tri, juce::PathStrokeType(1.2f));
                        g.drawLine(ix, iy - 2.0f, ix, iy + 0.8f, 1.2f);
                        g.fillEllipse(ix - 0.7f, iy + 1.6f, 1.4f, 1.4f);
                    } else {
                        g.drawEllipse(ix - 4.0f, iy - 4.0f, 8.0f, 8.0f, 1.2f);
                        g.drawLine(ix, iy, ix, iy - 2.4f, 1.2f);
                        g.drawLine(ix, iy, ix + 2.0f, iy + 0.6f, 1.2f);
                    }
                    g.setFont(roomstyle::roomFont(11.0f, juce::Font::bold));
                    g.drawText(juce::String(latencyMsValue, 1) + " ms",
                               badge.withTrimmedLeft(17.0f).withTrimmedRight(4.0f).toNearestInt(),
                               juce::Justification::centredLeft, false);
                }
            }
        }
        g.setColour(juce::Colour(0x18ffffff));
        if (sectionDivider1Y > 0)
            g.fillRect(LayoutMetrics::marginX, sectionDivider1Y, getWidth() - 2 * LayoutMetrics::marginX, 1);
        if (sectionDivider2Y > 0)
            g.fillRect(LayoutMetrics::marginX, sectionDivider2Y, getWidth() - 2 * LayoutMetrics::marginX, 1);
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

        pluginPillBounds = row(M::pillH);
        const int badgeW = latencyTier > 0 ? 78 : 0;
        pluginSummary.setBounds(pluginPillBounds.reduced(8, 1).withTrimmedRight(badgeW));
        pluginLatencyBadgeBounds = badgeW > 0
            ? pluginPillBounds.reduced(6, 4).removeFromRight(badgeW - 4)
            : juce::Rectangle<int>{};
        y += M::gapAfterPill;

        scan.setBounds(row(M::scanH));
        y += M::gapAfterScan;

        picker.setBounds(row(M::pickerH));
        y += M::gapAfterPicker;

        auto actionRow = row(M::actionRowH);
        const int bypassW = juce::jlimit(64, 78, juce::roundToInt(w * 0.25f));
        const int removeW = juce::jlimit(58, 74, juce::roundToInt(w * 0.22f));
        bypassButton.setBounds(actionRow.removeFromRight(bypassW));
        actionRow.removeFromRight(6);
        removeButton.setBounds(actionRow.removeFromRight(removeW).reduced(0, 1));
        actionRow.removeFromRight(6);
        edit.setBounds(actionRow.reduced(0, 1));
        y += M::gapAfterActionRow;

        wetOnly.setBounds(row(M::wetRowH));
        y += M::gapAfterWetRow;

        enable.setBounds(row(M::enableH));
        y += M::gapAfterEnable;

        sectionDivider1Y = y;
        y += 1 + M::divider1PadAfter;

        if (sendMute.isVisible()) {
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
        if (!scanController.isScanning())
            return;
        const auto state = scanController.step(known, formats, [this](const auto& progress) {
            showScanProgress(progress);
        });
        if (state == roomplugins::ScanController::StepState::running)
            return;
        if (state == roomplugins::ScanController::StepState::failed) {
            finishScan(TRANS("Plugin scan stopped unexpectedly. Try scanning again."));
            return;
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
        scanController.stop();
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
        if (!scanController.start(known, formats)) {
            finishScan(TRANS("Could not start the plugin scan."));
            return;
        }
        showScanProgress({});
        scanProgressBar.setVisible(true);
        resized();
        updateControls();
    }

    void forceUpdateControls() { updateControls(); }

    void loadPlugin(const juce::PluginDescription& description)
    {
        processor.setSharedReverbWetOnlyConfirmed(false);
        processor.setSharedReverbBypassed(false);
        wetOnly.setToggleState(false, juce::dontSendNotification);
        bypassButton.setToggleState(false, juce::dontSendNotification);
        loading = true;
        updateControls();
        roomplugins::ensureLv2FormatRefreshed(formats, description);
        auto safe = juce::Component::SafePointer<SharedReverbView>(this);
        formats.createPluginInstanceAsync(description, processor.getSampleRate(),
            processor.getCurrSamplesPerBlock(),
            [safe](std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error) {
                if (!safe)
                    return;
                safe->loading = false;
                const bool ok = instance && safe->processor.setSharedReverbPlugin(std::move(instance));
                if (ok && safe->processor.hasSharedReverbPlugin()) {
                    safe->lastPluginId = safe->processor.getSharedReverbPluginIdentifier();
                    safe->picker.setSelectedIdentifier(safe->lastPluginId);
                }
                safe->detail.setText(ok ? TRANS("Set the plugin's output to 100% wet.")
                                        : error.isNotEmpty() ? error : TRANS("This slot requires a stereo effect."),
                                     juce::dontSendNotification);
                safe->updateControls();
            });
    }

    void openEditor()
    {
        auto* proc = &processor;
        processor.showSharedReverbPluginEditor([proc](auto& plugin) {
            auto* content = plugin.getActiveEditor();
            if (content == nullptr && plugin.hasEditor())
                content = plugin.createEditorAndMakeActive();
            if (!content)
                content = new juce::GenericAudioProcessorEditor(plugin);
            auto editor =
                std::make_unique<SharedReverbWindow>(plugin.getName(), [proc] { proc->notifyPluginStateChanged(); });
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
        const bool havePlugin = processor.hasSharedReverbPlugin();
        const bool restoring = processor.isSharedReverbPluginRestoring();
        const bool busy = loading || restoring;
        const bool bypassed = processor.isSharedReverbBypassed();

        if (havePlugin) {
            const auto currentId = processor.getSharedReverbPluginIdentifier();
            if (currentId != lastPluginId) {
                lastPluginId = currentId;
                picker.setSelectedIdentifier(lastPluginId);
                if (detail.getText() == TRANS(juce::String::fromUTF8("Restoring saved reverb plugin\xE2\x80\xA6")))
                    detail.setText({}, juce::dontSendNotification);
            }
        } else {
            if (lastPluginId.isNotEmpty()) {
                lastPluginId.clear();
                picker.setSelectedIdentifier({});
            }
            if (restoring)
                detail.setText(TRANS(juce::String::fromUTF8("Restoring saved reverb plugin\xE2\x80\xA6")), juce::dontSendNotification);
        }

        const bool wetConfirmed = processor.isSharedReverbWetOnlyConfirmed();
        if (wetOnly.getToggleState() != wetConfirmed)
            wetOnly.setToggleState(wetConfirmed, juce::dontSendNotification);
        if (bypassButton.getToggleState() != bypassed)
            bypassButton.setToggleState(bypassed, juce::dontSendNotification);

        status.setText(!available ? TRANS("Join a room on a shared-reverb-capable server.")
                                  : free ? TRANS("Shared reverb is available")
                                         : TRANS("Shared reverb host: ") + host,
                       juce::dontSendNotification);

        juce::String summaryText;
        juce::String latencyTooltip;
        int latencyTierNow = 0;
        int latencySamples = 0;
        double latencyMs = 0.0;
        if (havePlugin) {
            summaryText = processor.getSharedReverbPluginName();
            const double sampleRate = processor.getSampleRate();
            if (sampleRate > 0.0) {
                latencySamples = processor.getSharedReverbLatencySamples();
                latencyMs = 1000.0 * latencySamples / sampleRate;
                latencyTooltip = TRANS("Plugin latency:") + " " + juce::String(latencyMs, 2) + " ms ("
                    + juce::String(latencySamples) + " " + TRANS("samples") + ")";
                if (!bypassed && latencySamples > 0)
                    latencyTierNow = latencyMs >= 10.0 ? 2 : 1;
                else
                    summaryText += juce::String::fromUTF8(" \xC2\xB7 ") + juce::String(latencyMs, 2) + " ms";
            }
            if (bypassed)
                summaryText += juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed");
        } else if (restoring) {
            summaryText = TRANS(juce::String::fromUTF8("Restoring saved reverb plugin\xE2\x80\xA6"));
        } else {
            summaryText = TRANS("No plugin loaded");
        }
        latencySamplesValue = latencySamples;
        latencyMsValue = latencyMs;
        pluginSummary.setText(summaryText, juce::dontSendNotification);
        pluginSummary.setTooltip(latencyTooltip.isNotEmpty() ? summaryText + "\n" + latencyTooltip : summaryText);
        pluginSummary.setColour(juce::Label::textColourId,
                                !havePlugin ? roomstyle::textMuted
                                            : bypassed ? roomstyle::textMuted
                                            : roomstyle::textPrimary);
        const bool tierChanged = latencyTier != latencyTierNow;
        if (pillHasPlugin != havePlugin || pillBypassed != bypassed || tierChanged) {
            pillHasPlugin = havePlugin;
            pillBypassed = bypassed;
            latencyTier = latencyTierNow;
            if (tierChanged)
                resized();
            repaint(pluginPillBounds);
        }

        const bool scanning = scanController.isScanning();
        enable.setButtonText(hosting ? TRANS("Stop hosting") : TRANS("Start hosting"));
        enable.setEnabled(hosting || (available && free && havePlugin && !busy && wetOnly.getToggleState()));
        scan.setEnabled(free && !scanning && !busy);
        picker.setPickerEnabled(free && !scanning && !busy);
        edit.setEnabled((free || hosting) && havePlugin && !busy);
        removeButton.setEnabled(havePlugin && !busy);
        bypassButton.setEnabled(havePlugin && !busy);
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
                &sendMute, &preFaderSend, &hostLevelLabel, &hostMeter, &sendLevelLabel, &sendMeter })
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
        if (scanController.isScanning() && !free && !hosting)
            finishScan(TRANS("Plugin scan stopped because another player started hosting."));
        if (!free && !hosting)
            processor.closeSharedReverbPluginEditor();
    }

    roomstyle::RoomLookAndFeel roomLookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Label status, pluginSummary, detail, hostLevelLabel, sendLevelLabel;
    juce::TextButton scan, edit, removeButton, enable;
    juce::ToggleButton wetOnly, bypassButton, mute, sendMute, preFaderSend;
    inline static const auto meterFlags = foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal;
    foleys::LevelMeter hostMeter { meterFlags }, sendMeter { meterFlags };
    juce::Slider level;
    roomplugins::PluginPicker picker;
    double scanProgress = -1.0;
    juce::ProgressBar scanProgressBar { scanProgress };
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> descriptions;
    roomplugins::ScanController scanController;
    bool loading = false;
    bool embedded = false;
    bool lastHosting = false;
    bool hostMeterActive = false, sendMeterActive = false;
    bool pillHasPlugin = false, pillBypassed = false;
    int latencyTier = 0;
    int latencySamplesValue = 0;
    double latencyMsValue = 0.0;
    juce::Rectangle<int> pluginLatencyBadgeBounds;
    juce::Rectangle<int> pluginPillBounds;
    juce::String lastPluginId;
    int sectionDivider1Y = 0, sectionDivider2Y = 0;
};
