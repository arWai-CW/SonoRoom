#pragma once

#include "RoomEffectPresets.h"
#include "RoomPeerReceiveInsert.h"
#include "RoomPluginPicker.h"
#include "RoomPluginScan.h"
#include "RoomStyle.h"

#if JUCE_LINUX
#include <cstdint>

struct _XDisplay;
#endif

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
    static constexpr int preferredHeight = 524;

    explicit View(std::weak_ptr<Insert> target) : insert(std::move(target))
    {
        formats->addDefaultFormats();
        if (auto xml = juce::parseXML(roomplugins::cacheFile()))
            known.recreateFromXml(*xml);

        scope.setText(TRANS(juce::String::fromUTF8("Receive inserts \xC2\xB7 Local mix and stream only")), juce::dontSendNotification);
        presetBox.setTextWhenNothingSelected(TRANS("Channel effect presets..."));
        presetBox.setTextWhenNoChoicesAvailable(TRANS("No saved presets"));
        presetBox.onChange = [this] { refresh(); };
        loadPresetButton.setButtonText(TRANS("Load"));
        savePresetButton.setButtonText(TRANS("Save"));
        deletePresetButton.setButtonText(TRANS("Delete"));
        loadPresetButton.onClick = [this] { loadSelectedPreset(); };
        savePresetButton.onClick = [this] { saveCurrentPreset(); };
        deletePresetButton.onClick = [this] { deleteSelectedPreset(); };
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Edit"));
        remove.setButtonText(TRANS("Remove"));
        up.setButtonText(TRANS("Move up"));
        down.setButtonText(TRANS("Move down"));
        bypass.setButtonText(TRANS("Bypass"));
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Insert"));
        picker.setPickerEnabled(false);
        scan.onClick = [this] { startScan(); };
        picker.onActivate = [this](const juce::PluginDescription& desc) { loadPlugin(desc); };
        edit.onClick = [this] { openEditor(); };
        remove.onClick = [this] {
            editor.reset();
            if (auto slot = insert.lock())
                slot->remove(selectedSlot());
            detail.setText({}, juce::dontSendNotification);
            refresh();
        };
        bypass.onClick = [this] {
            if (auto slot = insert.lock())
                slot->setBypassed(selectedSlot(), bypass.getToggleState());
            refresh();
        };
        up.onClick = [this] { moveSlot(-1); };
        down.onClick = [this] { moveSlot(1); };
        for (int i = 0; i < Insert::capacity; ++i) {
            rows[i].setRadioGroupId(1);
            rows[i].setClickingTogglesState(true);
            rows[i].onClick = [this, i] {
                selectedIndex = i;
                refresh();
            };
            addAndMakeVisible(rows[i]);
        }

        setLookAndFeel(&lookAndFeel);
        for (auto* control : std::initializer_list<juce::Component*>{
                &scope, &presetBox, &loadPresetButton, &savePresetButton, &deletePresetButton,
                &status, &detail, &scan, &picker, &bypass, &edit, &remove, &up, &down})
            addAndMakeVisible(control);

        refreshPresets();
        refreshChoices();
        refresh();
        // Only provide a default size when the view is not yet embedded in a
        // parent layout (e.g. a floating window). When hosted inside the room
        // surface's SideDrawer the parent assigns the bounds, so the view
        // must not fight that layout by resizing itself.
        if (getWidth() == 0 || getHeight() == 0)
            setSize(368, preferredHeight);
        startTimerHz(5);
    }

    ~View() override { setLookAndFeel(nullptr); }

    // Re-applies every static localized string after a live language change.
    // Dynamic, state-dependent strings (row labels, status, detail) are
    // refreshed continuously by refresh().
    void refreshLocalizedText()
    {
        scope.setText(TRANS(juce::String::fromUTF8("Receive inserts \xC2\xB7 Local mix and stream only")), juce::dontSendNotification);
        presetBox.setTextWhenNothingSelected(TRANS("Channel effect presets..."));
        presetBox.setTextWhenNoChoicesAvailable(TRANS("No saved presets"));
        loadPresetButton.setButtonText(TRANS("Load"));
        savePresetButton.setButtonText(TRANS("Save"));
        deletePresetButton.setButtonText(TRANS("Delete"));
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Edit"));
        remove.setButtonText(TRANS("Remove"));
        up.setButtonText(TRANS("Move up"));
        down.setButtonText(TRANS("Move down"));
        bypass.setButtonText(TRANS("Bypass"));
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Insert"));
        refresh();
    }

    bool matches(const std::weak_ptr<Insert>& target) const
    {
        return !insert.owner_before(target) && !target.owner_before(insert);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        scope.setBounds(area.removeFromTop(24));
        auto presetRow = area.removeFromTop(28);
        deletePresetButton.setBounds(presetRow.removeFromRight(58).reduced(2, 1));
        savePresetButton.setBounds(presetRow.removeFromRight(54).reduced(2, 1));
        loadPresetButton.setBounds(presetRow.removeFromRight(54).reduced(2, 1));
        presetBox.setBounds(presetRow.reduced(0, 1));
        area.removeFromTop(4);
        for (auto& row : rows)
            row.setBounds(area.removeFromTop(25).reduced(0, 1));
        status.setBounds(area.removeFromTop(24));
        picker.setBounds(area.removeFromTop(132));
        scan.setBounds(area.removeFromTop(26));
        auto buttons = area.removeFromTop(30);
        bypass.setBounds(buttons.removeFromLeft(76));
        edit.setBounds(buttons.removeFromLeft(52).reduced(2, 2));
        remove.setBounds(buttons.removeFromLeft(76).reduced(2, 2));
        up.setBounds(buttons.removeFromLeft(50).reduced(2, 2));
        down.setBounds(buttons.removeFromLeft(58).reduced(2, 2));
        detail.setBounds(area);
    }

private:
    struct PresetLoadBatch
    {
        struct LoadedSlot
        {
            std::unique_ptr<juce::AudioPluginInstance> plugin;
            juce::MemoryBlock state;
            bool bypassed = false;
        };
        roomeffectpresets::ChainPreset preset;
        Insert::Playback playback;
        std::vector<LoadedSlot> loaded;
        juce::StringArray failedNames;
    };

    const roomeffectpresets::PresetEntry* selectedPresetEntry() const
    {
        const int id = presetBox.getSelectedId();
        if (id > 0 && id <= (int)presets.size())
            return &presets[(size_t)(id - 1)];
        return nullptr;
    }

    void refreshPresets(const juce::String& selectName = {})
    {
        juce::String wanted = selectName;
        if (wanted.isEmpty())
            if (const auto* current = selectedPresetEntry())
                wanted = current->name;

        presets = roomeffectpresets::listPresets();
        presetBox.clear(juce::dontSendNotification);
        int selectedId = 0;
        for (int i = 0; i < (int)presets.size(); ++i) {
            presetBox.addItem(presets[(size_t)i].name, i + 1);
            if (wanted.isNotEmpty() && presets[(size_t)i].name.equalsIgnoreCase(wanted))
                selectedId = i + 1;
        }
        if (selectedId > 0)
            presetBox.setSelectedId(selectedId, juce::dontSendNotification);
        else
            presetBox.setSelectedId(0, juce::dontSendNotification);
    }

    void saveCurrentPreset()
    {
        auto slot = insert.lock();
        if (!slot)
            return;
        juce::String initialName;
        if (const auto* current = selectedPresetEntry())
            initialName = current->name;

        auto* alert = new juce::AlertWindow(TRANS("Save Channel Effect Preset"),
                                            TRANS("Enter a name for this effect chain:"),
                                            juce::MessageBoxIconType::NoIcon);
        alert->addTextEditor("presetName", initialName, TRANS("Preset name:"));
        alert->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        juce::Component::SafePointer<View> safe(this);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safe, alert](int result) {
            if (result != 1 || !safe)
                return;
            const auto name = alert->getTextEditorContents("presetName").trim();
            if (name.isEmpty())
                return;
            auto target = safe->insert.lock();
            if (!target)
                return;
            auto preset = roomeffectpresets::captureInsert(*target, name);
            if (preset.slots.empty())
                return;
            if (roomeffectpresets::savePreset(preset)) {
                safe->refreshPresets(name);
                safe->detail.setText(TRANS("Saved preset:") + " " + name, juce::dontSendNotification);
            } else {
                safe->detail.setText(TRANS("Could not save preset."), juce::dontSendNotification);
            }
            safe->refresh();
        }), true);
    }

    void loadSelectedPreset()
    {
        auto slot = insert.lock();
        const auto* entry = selectedPresetEntry();
        if (!slot || !entry)
            return;
        const auto playback = slot->getPlayback();
        if (playback.rate <= 0 || playback.blockSize <= 0)
            return;
        auto loadedPreset = roomeffectpresets::loadPreset(entry->file);
        if (!loadedPreset || loadedPreset->slots.empty()) {
            detail.setText(TRANS("Could not load preset."), juce::dontSendNotification);
            refresh();
            return;
        }
        loading = true;
        detail.setText(TRANS(juce::String::fromUTF8("Loading preset\xE2\x80\xA6")), juce::dontSendNotification);
        refresh();

        auto batch = std::make_shared<PresetLoadBatch>();
        batch->preset = std::move(*loadedPreset);
        batch->playback = playback;
        loadNextPresetSlot(std::move(batch), 0);
    }

    void loadNextPresetSlot(std::shared_ptr<PresetLoadBatch> batch, size_t index)
    {
        if (index >= batch->preset.slots.size()) {
            loading = false;
            auto target = insert.lock();
            if (!target) {
                refresh();
                return;
            }
            if (batch->loaded.empty()) {
                detail.setText(TRANS("Could not load any plugins from preset."), juce::dontSendNotification);
                refresh();
                return;
            }
            editor.reset();
            target->clear();
            int outIndex = 0;
            int installed = 0;
            for (auto& item : batch->loaded) {
                if (outIndex >= Insert::capacity)
                    break;
                if (target->install(outIndex, std::move(item.plugin), item.bypassed, &item.state)) {
                    ++outIndex;
                    ++installed;
                }
            }
            if (!batch->failedNames.isEmpty()) {
                detail.setText(TRANS("Preset loaded with missing plugins:") + " " + batch->failedNames.joinIntoString(", "),
                               juce::dontSendNotification);
            } else if (installed > 0) {
                detail.setText(TRANS("Loaded preset:") + " " + batch->preset.name, juce::dontSendNotification);
            } else {
                detail.setText(TRANS(juce::String::fromUTF8("The effect must support this participant\xE2\x80\x99s mono or stereo layout.")),
                               juce::dontSendNotification);
            }
            refresh();
            return;
        }

        const auto& snap = batch->preset.slots[index];
        juce::Component::SafePointer<View> safe(this);
        formats->createPluginInstanceAsync(snap.description, batch->playback.rate, batch->playback.blockSize,
            [safe, manager = formats, batch, index](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String&) {
                juce::ignoreUnused(manager);
                if (!safe)
                    return;
                const auto& item = batch->preset.slots[index];
                if (plugin) {
                    batch->loaded.push_back({ std::move(plugin), item.state, item.bypassed });
                } else {
                    batch->failedNames.add(item.description.name.isNotEmpty() ? item.description.name : item.description.fileOrIdentifier);
                }
                safe->loadNextPresetSlot(batch, index + 1);
            });
    }

    void deleteSelectedPreset()
    {
        const auto* entry = selectedPresetEntry();
        if (!entry)
            return;
        const auto name = entry->name;
        if (roomeffectpresets::deletePreset(entry->file)) {
            refreshPresets();
            detail.setText(TRANS("Deleted preset:") + " " + name, juce::dontSendNotification);
        } else {
            detail.setText(TRANS("Could not delete preset."), juce::dontSendNotification);
        }
        refresh();
    }
    int selectedSlot() const { return selectedIndex; }

    void moveSlot(int direction)
    {
        const int from = selectedSlot(), to = from + direction;
        if (auto slot = insert.lock(); slot && juce::isPositiveAndBelow(to, Insert::capacity)) {
            slot->move(from, to);
            selectedIndex = to;
        }
        refresh();
    }

    void refreshChoices()
    {
        roomplugins::removeMissingTypes(known, *formats);
        known.sort(juce::KnownPluginList::sortAlphabetically, true);
        descriptions.clear();
        for (const auto& desc : known.getTypes()) {
            if (!desc.isInstrument && (desc.pluginFormatName == "VST3" || desc.pluginFormatName == "AudioUnit"))
                descriptions.add(desc);
        }
        picker.setPlugins(descriptions);
    }

    void startScan()
    {
        roomplugins::dataDirectory().createDirectory();
        scanProcess = std::make_unique<roomplugins::ScanProcess>();
        if (!scanProcess->start(known)) {
            scanProcess.reset();
            detail.setText(TRANS("Could not start the plugin scan."), juce::dontSendNotification);
        } else {
            detail.setText(TRANS(juce::String::fromUTF8("Scanning installed plugins\xE2\x80\xA6")), juce::dontSendNotification);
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

    void loadPlugin(const juce::PluginDescription& description)
    {
        auto slot = insert.lock();
        if (!slot)
            return;
        const auto playback = slot->getPlayback();
        if (playback.rate <= 0 || playback.blockSize <= 0)
            return;
        loading = true;
        const int index = selectedSlot();
        const auto expected = slot->getPlugin(index);
        detail.setText(TRANS(juce::String::fromUTF8("Loading plugin\xE2\x80\xA6")), juce::dontSendNotification);
        refresh();
        juce::Component::SafePointer<View> safe(this);
        formats->createPluginInstanceAsync(description, playback.rate, playback.blockSize,
            [safe, manager = formats, index, expected](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& error) {
                juce::ignoreUnused(manager);
                if (!safe)
                    return;
                safe->loading = false;
                auto target = safe->insert.lock();
                if (target && plugin) {
                    if (target->getPlugin(index) != expected) {
                        safe->detail.setText(TRANS("The chain changed. Choose the plugin again."), juce::dontSendNotification);
                    } else {
                        if (safe->editor && safe->editor->plugin == expected)
                            safe->editor.reset();
                        safe->detail.setText(target->install(index, std::move(plugin)) ? juce::String()
                            : TRANS(juce::String::fromUTF8("The effect must support this participant\xE2\x80\x99s mono or stereo layout.")),
                            juce::dontSendNotification);
                    }
                } else {
                    safe->detail.setText(error, juce::dontSendNotification);
                }
                safe->refresh();
            });
    }

    void showEditorWindow(juce::Component& window)
    {
#if JUCE_LINUX
        const auto child = reinterpret_cast<std::uintptr_t>(window.getWindowHandle());
        const auto owner = reinterpret_cast<std::uintptr_t>(getTopLevelComponent()->getWindowHandle());
        if (child && owner && child != owner) {
            static juce::DynamicLibrary x11("libX11.so.6");
            const auto open = reinterpret_cast<_XDisplay* (*)(const char*)>(x11.getFunction("XOpenDisplay"));
            const auto setTransient = reinterpret_cast<int (*)(_XDisplay*, unsigned long, unsigned long)>(
                x11.getFunction("XSetTransientForHint"));
            const auto close = reinterpret_cast<int (*)(_XDisplay*)>(x11.getFunction("XCloseDisplay"));
            if (open && setTransient && close) {
                if (auto* display = open(nullptr)) {
                    setTransient(display, child, owner);
                    close(display);
                }
            }
        }
#endif
        window.setVisible(true);
        window.toFront(true);
    }

    void openEditor()
    {
        auto slot = insert.lock();
        auto plugin = slot ? slot->getPlugin(selectedSlot()) : Insert::Plugin();
        if (!plugin)
            return;
        if (editor && editor->plugin != plugin)
            editor.reset();
        if (!editor) {
            if (auto* active = plugin->getActiveEditor()) {
                showEditorWindow(*active->getTopLevelComponent());
                return;
            }
            auto* content = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(*plugin);
            editor = std::make_unique<EffectEditor>(std::move(plugin), content);
        }
        showEditorWindow(*editor);
    }

    void refresh()
    {
        const auto slot = insert.lock();
        const auto chain = slot ? slot->getSlots() : std::array<Insert::SlotStatus, Insert::capacity> {};
        const auto channels = slot ? slot->getReceiveChannels() : 0;
        const auto playback = slot ? slot->getPlayback() : Insert::Playback {};
        const bool supported = channels == 1 || channels == 2;
        const bool busy = loading || scanProcess != nullptr;
        scan.setEnabled(slot && !busy);
        const bool hasSelectedPreset = selectedPresetEntry() != nullptr;
        presetBox.setEnabled(slot && !busy);
        loadPresetButton.setEnabled(slot && hasSelectedPreset && playback.rate > 0 && playback.blockSize > 0 && !busy);
        deletePresetButton.setEnabled(hasSelectedPreset && !busy);
        int count = 0;
        int totalLatency = 0;
        bool editorStillLoaded = false;
        const auto latency = [playback](int samples) {
            return juce::String(playback.rate > 0 ? 1000.0 * samples / playback.rate : 0.0, 2) + " ms";
        };
        for (int i = 0; i < Insert::capacity; ++i) {
            const auto& item = chain[i];
            auto label = juce::String(i + 1) + ".  ";
            if (item.plugin) {
                ++count;
                label += item.plugin->getName() + "  |  " + latency(item.latencySamples);
                if (item.bypassed)
                    label += juce::String::fromUTF8("  \xC2\xB7  ") + TRANS("Bypassed");
                else if (item.channels != channels)
                    label += juce::String::fromUTF8("  \xC2\xB7  ") + TRANS("Inactive");
                else if (playback.rate > 0)
                    totalLatency += item.latencySamples;
                if (editor && editor->plugin == item.plugin)
                    editorStillLoaded = true;
            } else {
                label += TRANS("Empty");
            }
            rows[i].setButtonText(label);
            rows[i].setTooltip(label);
            rows[i].setEnabled(slot && !loading && (item.plugin || i == count));
        }
        if (editor && !editorStillLoaded)
            editor.reset();
        const auto index = juce::jmin(selectedSlot(), juce::jmin(count, Insert::capacity - 1));
        selectedIndex = index;
        rows[index].setToggleState(true, juce::dontSendNotification);
        const auto& selected = chain[index];
        picker.setPickerEnabled(slot && playback.rate > 0 && playback.blockSize > 0 && !busy);
        if (selected.plugin)
            picker.setSelectedIdentifier(selected.plugin->getPluginDescription().createIdentifierString());
        else
            picker.setSelectedIdentifier({});
        savePresetButton.setEnabled(slot && count > 0 && !busy);
        bypass.setEnabled(selected.plugin != nullptr && !loading);
        edit.setEnabled(selected.plugin != nullptr && !loading);
        remove.setEnabled(selected.plugin != nullptr && !loading);
        up.setEnabled(index > 0 && selected.plugin && !loading);
        down.setEnabled(index + 1 < count && !loading);
        bypass.setToggleState(selected.bypassed, juce::dontSendNotification);

        juce::String message;
        if (!slot) {
            editor.reset();
            message = TRANS("Participant disconnected.");
        } else if (channels == 0) {
            message = TRANS(juce::String::fromUTF8("Waiting for the participant\xE2\x80\x99s audio format."));
        } else if (!supported) {
            message = TRANS("Receive plugins require mono or stereo audio.");
        } else if (playback.rate <= 0)
            message = TRANS("Audio device stopped.");
        else
            message = TRANS("Total latency:") + " " + latency(totalLatency);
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
    juce::ComboBox presetBox;
    juce::TextButton loadPresetButton, savePresetButton, deletePresetButton;
    std::vector<roomeffectpresets::PresetEntry> presets;
    juce::TextButton scan, edit, remove, up, down;
    juce::ToggleButton bypass;
    roomplugins::PluginPicker picker;
    std::array<juce::TextButton, Insert::capacity> rows;
    int selectedIndex = 0;
    bool loading = false;
};
}
