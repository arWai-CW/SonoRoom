#pragma once

#include "RoomPeerReceiveInsert.h"
#include "RoomPluginScan.h"
#include "RoomStyle.h"

namespace roompeerreceive
{
class Window final : public juce::DocumentWindow
{
public:
    explicit Window(const juce::String& title)
        : DocumentWindow(title, roomstyle::inkBg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setAlwaysOnTop(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

class View final : public juce::Component, private juce::Timer
{
public:
    explicit View(std::weak_ptr<Insert> target) : insert(std::move(target))
    {
        formats->addDefaultFormats();
        if (auto xml = juce::parseXML(roomplugins::cacheFile()))
            known.recreateFromXml(*xml);

        scope.setText(TRANS("Only your local mix and stream output use this effect."), juce::dontSendNotification);
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Open editor"));
        remove.setButtonText(TRANS("Remove"));
        bypass.setButtonText(TRANS("Bypass"));
        choices.setTextWhenNothingSelected(TRANS("Choose a VST3 or Audio Unit effect"));
        scan.onClick = [this] { startScan(); };
        choices.onChange = [this] { loadSelection(); };
        edit.onClick = [this] { openEditor(); };
        remove.onClick = [this] {
            editor.reset();
            if (auto slot = insert.lock())
                slot->remove();
            detail.setText({}, juce::dontSendNotification);
            refresh();
        };
        bypass.onClick = [this] {
            if (auto slot = insert.lock())
                slot->setBypassed(bypass.getToggleState());
            refresh();
        };

        setLookAndFeel(&lookAndFeel);
        for (auto* control : std::initializer_list<juce::Component*>{
                &scope, &status, &detail, &scan, &choices, &bypass, &edit, &remove})
            addAndMakeVisible(control);

        refreshChoices();
        refresh();
        setSize(470, 164);
        startTimerHz(5);
    }

    ~View() override { setLookAndFeel(nullptr); }

    bool matches(const std::weak_ptr<Insert>& target) const
    {
        return !insert.owner_before(target) && !target.owner_before(insert);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        scope.setBounds(area.removeFromTop(24));
        auto picker = area.removeFromTop(30);
        scan.setBounds(picker.removeFromRight(152));
        picker.removeFromRight(6);
        choices.setBounds(picker);
        status.setBounds(area.removeFromTop(24));
        auto buttons = area.removeFromTop(30);
        bypass.setBounds(buttons.removeFromLeft(88));
        edit.setBounds(buttons.removeFromLeft(112).reduced(3, 0));
        remove.setBounds(buttons.removeFromLeft(85).reduced(3, 0));
        detail.setBounds(area);
    }

private:
    void refreshChoices()
    {
        roomplugins::removeMissingTypes(known, *formats);
        known.sort(juce::KnownPluginList::sortAlphabetically, true);
        descriptions.clear();
        choices.clear(juce::dontSendNotification);
        for (const auto& desc : known.getTypes()) {
            if (!desc.isInstrument && (desc.pluginFormatName == "VST3" || desc.pluginFormatName == "AudioUnit")) {
                descriptions.add(desc);
                choices.addItem(desc.name + " (" + desc.pluginFormatName + ")", descriptions.size());
            }
        }
    }

    void startScan()
    {
        roomplugins::dataDirectory().createDirectory();
        scanProcess = std::make_unique<roomplugins::ScanProcess>();
        if (!scanProcess->start(known)) {
            scanProcess.reset();
            detail.setText(TRANS("Could not start the plugin scan."), juce::dontSendNotification);
        } else {
            detail.setText(TRANS("Scanning installed plugins…"), juce::dontSendNotification);
        }
        refresh();
    }

    void timerCallback() override
    {
        if (scanProcess && !scanProcess->running()) {
            auto xml = scanProcess->result();
            scanProcess->saveGuard();
            scanProcess.reset();
            if (xml && xml->hasTagName("KNOWNPLUGINS")) {
                known.recreateFromXml(*xml);
                refreshChoices();
                if (auto cache = known.createXml()) {
                    cache->deleteAllChildElementsWithTagName("BLACKLISTED");
                    cache->writeTo(roomplugins::cacheFile());
                }
                detail.setText(descriptions.isEmpty() ? TRANS("No compatible plugins found.") : juce::String(),
                               juce::dontSendNotification);
            } else {
                detail.setText(TRANS("Plugin scan did not finish. Scan again to skip the failing plugin."),
                               juce::dontSendNotification);
            }
        }
        refresh();
    }

    void loadSelection()
    {
        auto slot = insert.lock();
        const int selected = choices.getSelectedId() - 1;
        if (!slot || !juce::isPositiveAndBelow(selected, descriptions.size()))
            return;
        const auto playback = slot->getPlayback();
        if (playback.rate <= 0 || playback.blockSize <= 0)
            return;
        loading = true;
        detail.setText(TRANS("Loading plugin…"), juce::dontSendNotification);
        refresh();
        juce::Component::SafePointer<View> safe(this);
        formats->createPluginInstanceAsync(descriptions.getReference(selected), playback.rate, playback.blockSize,
            [safe, manager = formats](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& error) {
                juce::ignoreUnused(manager);
                if (!safe)
                    return;
                safe->loading = false;
                safe->choices.setSelectedId(0, juce::dontSendNotification);
                auto target = safe->insert.lock();
                if (target && plugin) {
                    safe->editor.reset();
                    safe->detail.setText(target->install(std::move(plugin)) ? juce::String()
                        : TRANS("The effect must support this participant’s mono or stereo layout."),
                        juce::dontSendNotification);
                } else {
                    safe->detail.setText(error, juce::dontSendNotification);
                }
                safe->refresh();
            });
    }

    void openEditor()
    {
        auto slot = insert.lock();
        auto plugin = slot ? slot->getPlugin() : Insert::Plugin();
        if (!plugin)
            return;
        if (!editor) {
            auto* content = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(*plugin);
            editor = std::make_unique<EffectEditor>(std::move(plugin), content);
        }
        editor->setVisible(true);
        editor->toFront(true);
    }

    void refresh()
    {
        const auto slot = insert.lock();
        const auto plugin = slot ? slot->getPlugin() : Insert::Plugin();
        const auto channels = slot ? slot->getReceiveChannels() : 0;
        const auto playback = slot ? slot->getPlayback() : Insert::Playback {};
        const bool supported = channels == 1 || channels == 2;
        const bool busy = loading || scanProcess != nullptr;
        scan.setEnabled(slot && !busy);
        choices.setEnabled(slot && supported && playback.rate > 0 && !busy);
        bypass.setEnabled(plugin != nullptr);
        edit.setEnabled(plugin != nullptr && !loading);
        remove.setEnabled(plugin != nullptr && !loading);
        bypass.setToggleState(slot && slot->isBypassed(), juce::dontSendNotification);

        juce::String message;
        if (!slot) {
            editor.reset();
            message = TRANS("Participant disconnected.");
        } else if (plugin) {
            if (slot->getPluginChannels() != channels) {
                message = plugin->getName() + " — " + TRANS("Inactive: receive channel layout changed.");
            } else if (playback.rate <= 0) {
                message = plugin->getName() + " — " + TRANS("Audio device stopped.");
            } else {
                const auto milliseconds = 1000.0 * slot->getLatencySamples() / playback.rate;
                message = plugin->getName() + " — " + TRANS("Plugin latency:") + " "
                    + juce::String(milliseconds, 1) + " ms";
            }
        } else if (channels == 0) {
            message = TRANS("Waiting for the participant’s audio format.");
        } else if (!supported) {
            message = TRANS("Receive plugins require mono or stereo audio.");
        } else {
            message = TRANS("No receive plugin loaded.");
        }
        status.setText(message, juce::dontSendNotification);
    }

    struct EffectEditor final : juce::DocumentWindow
    {
        EffectEditor(Insert::Plugin instance, juce::AudioProcessorEditor* content)
            : DocumentWindow(instance->getName(), roomstyle::inkBg, closeButton), plugin(std::move(instance))
        {
            setUsingNativeTitleBar(true);
            setAlwaysOnTop(true);
            setContentOwned(content, true);
            centreWithSize(getWidth(), getHeight());
        }
        ~EffectEditor() override { clearContentComponent(); }
        void closeButtonPressed() override { setVisible(false); }
        Insert::Plugin plugin;
    };

    roomstyle::RoomLookAndFeel lookAndFeel;
    std::weak_ptr<Insert> insert;
    std::shared_ptr<juce::AudioPluginFormatManager> formats = std::make_shared<juce::AudioPluginFormatManager>();
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> descriptions;
    std::unique_ptr<roomplugins::ScanProcess> scanProcess;
    std::unique_ptr<EffectEditor> editor;
    juce::Label scope, status, detail;
    juce::TextButton scan, edit, remove;
    juce::ToggleButton bypass;
    juce::ComboBox choices;
    bool loading = false;
};
}
