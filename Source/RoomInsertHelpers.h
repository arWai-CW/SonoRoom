// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomEffectPresets.h"
#include "RoomPeerReceiveInsert.h"
#include "RoomPluginPicker.h"
#include "RoomPluginScan.h"
#include "RoomStyle.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#if JUCE_LINUX
#include <cstdint>

struct _XDisplay;
#endif

namespace roomplugins
{
namespace detail
{
inline void applyTransientHintIfLinux(juce::Component& window, juce::Component* parentWindow)
{
#if JUCE_LINUX
    if (parentWindow == nullptr)
        return;
    const auto child = reinterpret_cast<std::uintptr_t>(window.getWindowHandle());
    auto* top = parentWindow->getTopLevelComponent();
    const auto owner = top != nullptr ? reinterpret_cast<std::uintptr_t>(top->getWindowHandle()) : 0;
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
#else
    juce::ignoreUnused(window, parentWindow);
#endif
}

inline juce::Array<juce::PluginDescription> loadFilteredDescriptions(
    juce::KnownPluginList& known,
    juce::AudioPluginFormatManager& formats,
    bool allowAllNonInstrumentFormats)
{
    removeMissingTypes(known, formats);
    known.sort(juce::KnownPluginList::sortAlphabetically, true);
    juce::Array<juce::PluginDescription> result;
    for (const auto& desc : known.getTypes()) {
        if (desc.isInstrument)
            continue;
        if (allowAllNonInstrumentFormats
            || desc.pluginFormatName == "VST3"
            || desc.pluginFormatName == "AudioUnit") {
            result.add(desc);
        }
    }
    return result;
}
} // namespace detail

// Shared registry of native plugin editor windows across Mixer strips and
// roompeerreceive::View so multiple simultaneous plugin UIs stay open, cascade
// cleanly, and auto-close when their owning insert expires or drops the plugin.
class EditorManager final : private juce::Timer
{
public:
    EditorManager() = default;

    ~EditorManager() override
    {
        stopTimer();
        windows.clear();
    }

    void openOrFocus(std::shared_ptr<juce::AudioPluginInstance> plugin,
                     std::weak_ptr<roompeerreceive::Insert> ownerInsert,
                     const juce::String& channelName,
                     juce::Component* parentWindow = nullptr)
    {
        if (!plugin)
            return;

        if (auto* existing = findWindow(plugin.get())) {
            detail::applyTransientHintIfLinux(*existing, parentWindow);
            existing->setVisible(true);
            existing->toFront(true);
            return;
        }

        if (auto* active = plugin->getActiveEditor()) {
            if (auto* top = active->getTopLevelComponent()) {
                detail::applyTransientHintIfLinux(*top, parentWindow);
                top->setVisible(true);
                top->toFront(true);
                return;
            }
        }

        auto* content = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
        if (content == nullptr)
            content = new juce::GenericAudioProcessorEditor(*plugin);

        juce::WeakReference<EditorManager> self(this);
        auto window = std::make_unique<ManagedEditorWindow>(
            std::move(plugin),
            std::move(ownerInsert),
            channelName,
            content,
            [self](ManagedEditorWindow* closedWindow) {
                juce::MessageManager::callAsync([self, closedWindow] {
                    if (!self)
                        return;
                    self->removeWindow(closedWindow);
                });
            });

        positionNewWindow(*window);
        detail::applyTransientHintIfLinux(*window, parentWindow);
        window->setVisible(true);
        window->toFront(true);
        windows.push_back(std::move(window));

        if (!isTimerRunning())
            startTimerHz(2);
    }

    void closeFor(const juce::AudioPluginInstance* plugin)
    {
        if (plugin == nullptr)
            return;
        windows.erase(std::remove_if(windows.begin(), windows.end(),
                                     [plugin](const auto& w) { return w->plugin.get() == plugin; }),
                      windows.end());
        if (windows.empty())
            stopTimer();
    }

    void closeForInsert(const std::weak_ptr<roompeerreceive::Insert>& insert)
    {
        if (insert.expired())
            return;
        windows.erase(std::remove_if(windows.begin(), windows.end(),
                                     [&insert](const auto& w) {
                                         return w->ownedByInsert
                                             && !w->ownerInsert.owner_before(insert)
                                             && !insert.owner_before(w->ownerInsert);
                                     }),
                      windows.end());
        if (windows.empty())
            stopTimer();
    }

    bool isOpen(const juce::AudioPluginInstance* plugin) const
    {
        if (plugin == nullptr)
            return false;
        const auto* window = findWindow(plugin);
        return window != nullptr && window->isVisible();
    }

private:
    struct ManagedEditorWindow final : public juce::DocumentWindow
    {
        ManagedEditorWindow(std::shared_ptr<juce::AudioPluginInstance> instance,
                            std::weak_ptr<roompeerreceive::Insert> owner,
                            const juce::String& channelName,
                            juce::AudioProcessorEditor* content,
                            std::function<void(ManagedEditorWindow*)> onClosedIn)
            : juce::DocumentWindow(
                  channelName.isNotEmpty()
                      ? (instance->getName() + " - " + channelName)
                      : instance->getName(),
                  roomstyle::inkBg,
                  closeButton),
              plugin(std::move(instance)),
              ownerInsert(std::move(owner)),
              ownedByInsert(!ownerInsert.expired()),
              onClosed(std::move(onClosedIn))
        {
            setUsingNativeTitleBar(true);
            setAlwaysOnTop(true);
            setResizable(content->isResizable(), false);
            setContentOwned(content, true);
        }

        // Destroy the editor before releasing the plugin shared_ptr.
        ~ManagedEditorWindow() override
        {
            clearContentComponent();
        }

        void closeButtonPressed() override
        {
            setVisible(false);
            if (onClosed)
                onClosed(this);
        }

        std::shared_ptr<juce::AudioPluginInstance> plugin;
        std::weak_ptr<roompeerreceive::Insert> ownerInsert;
        bool ownedByInsert = false;
        std::function<void(ManagedEditorWindow*)> onClosed;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ManagedEditorWindow)
    };

    ManagedEditorWindow* findWindow(const juce::AudioPluginInstance* plugin) const
    {
        for (const auto& window : windows)
            if (window->plugin.get() == plugin)
                return window.get();
        return nullptr;
    }

    void removeWindow(const ManagedEditorWindow* target)
    {
        windows.erase(std::remove_if(windows.begin(), windows.end(),
                                     [target](const auto& w) { return w.get() == target; }),
                      windows.end());
        if (windows.empty())
            stopTimer();
    }

    void positionNewWindow(ManagedEditorWindow& window) const
    {
        window.centreWithSize(window.getWidth(), window.getHeight());
        const int cascadeIndex = static_cast<int>(windows.size() % 8);
        if (cascadeIndex == 0)
            return;

        const int offset = cascadeIndex * 28;
        auto bounds = window.getBounds().translated(offset, offset);
        if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(window.getBounds()))
            bounds = bounds.constrainedWithin(display->userArea);
        window.setBounds(bounds);
    }

    void timerCallback() override
    {
        windows.erase(std::remove_if(windows.begin(), windows.end(),
                                     [](const auto& w) {
                                         if (!w->ownedByInsert)
                                             return false;
                                         auto owner = w->ownerInsert.lock();
                                         if (!owner)
                                             return true;
                                         const auto slots = owner->getSlots();
                                         for (const auto& slot : slots)
                                             if (slot.plugin.get() == w->plugin.get())
                                                 return false;
                                         return true;
                                     }),
                      windows.end());
        if (windows.empty())
            stopTimer();
    }

    std::vector<std::unique_ptr<ManagedEditorWindow>> windows;

    JUCE_DECLARE_WEAK_REFERENCEABLE(EditorManager)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditorManager)
};

// Compact dark-studio plugin picker popover hosted inside a desktop CallOutBox.
class InlinePickerPopover final : public juce::Component, private juce::Timer
{
public:
    using DoneCallback = std::function<void(const juce::String& error)>;
    using PickCallback = std::function<void(const juce::PluginDescription&, DoneCallback)>;
    using PickWithFormatsCallback = std::function<void(const juce::PluginDescription&,
                                                       std::shared_ptr<juce::AudioPluginFormatManager>,
                                                       DoneCallback)>;

    static void show(juce::Component& anchor,
                     const juce::String& title,
                     bool allowAllNonInstrumentFormats,
                     const juce::String& selectedIdentifier,
                     PickCallback onPick,
                     const juce::String& actionText = TRANS("Insert"))
    {
        show(anchor, title, allowAllNonInstrumentFormats, selectedIdentifier,
             [cb = std::move(onPick)](const juce::PluginDescription& desc,
                                      std::shared_ptr<juce::AudioPluginFormatManager>,
                                      DoneCallback done) {
                 if (cb)
                     cb(desc, std::move(done));
                 else if (done)
                     done({});
             },
             actionText);
    }

    static void show(juce::Component& anchor,
                     const juce::String& title,
                     bool allowAllNonInstrumentFormats,
                     const juce::String& selectedIdentifier,
                     PickWithFormatsCallback onPick,
                     const juce::String& actionText = TRANS("Insert"))
    {
        auto popover = std::make_unique<InlinePickerPopover>(
            title, allowAllNonInstrumentFormats, selectedIdentifier, std::move(onPick), actionText);
        juce::Component::SafePointer<InlinePickerPopover> safe(popover.get());
        juce::CallOutBox::launchAsynchronously(std::move(popover), anchor.getScreenBounds(), nullptr);
        juce::MessageManager::callAsync([safe] {
            if (safe)
                safe->picker.focusSearch();
        });
    }

    InlinePickerPopover(const juce::String& title,
                        bool allowAllNonInstrumentFormatsIn,
                        const juce::String& selectedIdentifier,
                        PickWithFormatsCallback onPickIn,
                        const juce::String& actionText)
        : allowAllNonInstrumentFormats(allowAllNonInstrumentFormatsIn),
          onPick(std::move(onPickIn))
    {
        setLookAndFeel(&lookAndFeel);
        formats->addDefaultFormats();

        titleLabel.setText(title, juce::dontSendNotification);
        titleLabel.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
        titleLabel.setColour(juce::Label::textColourId, roomstyle::textPrimary);
        titleLabel.setJustificationType(juce::Justification::centredLeft);
        titleLabel.setMinimumHorizontalScale(0.85f);

        scanButton.setButtonText(TRANS("Scan"));
        scanButton.setTooltip(TRANS("Scan installed plugins"));
        scanButton.onClick = [this] { startScan(); };

        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(actionText);
        picker.setSelectedIdentifier(selectedIdentifier);
        picker.onActivate = [this](const juce::PluginDescription& desc) { activatePlugin(desc); };

        statusLabel.setFont(roomstyle::roomFont(11.5f));
        statusLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
        statusLabel.setJustificationType(juce::Justification::centredLeft);
        statusLabel.setVisible(false);

        addAndMakeVisible(titleLabel);
        addAndMakeVisible(scanButton);
        addAndMakeVisible(picker);
        addChildComponent(statusLabel);

        loadCachedPlugins();
        setSize(336, 380);
    }

    ~InlinePickerPopover() override
    {
        stopTimer();
        scanProcess.reset();
        localScan.reset();
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        auto topBar = area.removeFromTop(26);
        scanButton.setBounds(topBar.removeFromRight(58).reduced(0, 1));
        topBar.removeFromRight(6);
        titleLabel.setBounds(topBar);
        area.removeFromTop(6);

        if (statusLabel.isVisible()) {
            statusLabel.setBounds(area.removeFromBottom(20));
            area.removeFromBottom(4);
        }
        picker.setBounds(area);
    }

private:
    void setStatus(const juce::String& text, bool isError = false)
    {
        const bool shouldShow = text.isNotEmpty();
        statusLabel.setText(text, juce::dontSendNotification);
        statusLabel.setColour(juce::Label::textColourId,
                              isError ? roomstyle::redMutedText : roomstyle::textMuted);
        if (statusLabel.isVisible() != shouldShow) {
            statusLabel.setVisible(shouldShow);
            resized();
        }
    }

    void loadCachedPlugins()
    {
        if (auto xml = juce::parseXML(cacheFile()))
            known.recreateFromXml(*xml);
        refreshChoices();
    }

    void saveCachedPlugins()
    {
        const auto file = cacheFile();
        file.getParentDirectory().createDirectory();
        if (auto xml = known.createXml()) {
            xml->deleteAllChildElementsWithTagName("BLACKLISTED");
            xml->writeTo(file);
        }
    }

    void refreshChoices()
    {
        auto descriptions = detail::loadFilteredDescriptions(known, *formats, allowAllNonInstrumentFormats);
        picker.setPlugins(descriptions);
    }

    void activatePlugin(const juce::PluginDescription& desc)
    {
        if (scanning || !onPick)
            return;

        picker.setPickerEnabled(false);
        scanButton.setEnabled(false);
        setStatus(TRANS("Loading plugin..."));

        juce::Component::SafePointer<InlinePickerPopover> safe(this);
        onPick(desc, formats, [safe](const juce::String& error) {
            if (!safe)
                return;
            if (error.isEmpty()) {
                if (auto* box = safe->findParentComponentOfClass<juce::CallOutBox>())
                    box->dismiss();
                return;
            }
            safe->picker.setPickerEnabled(true);
            safe->scanButton.setEnabled(true);
            safe->setStatus(error, true);
        });
    }

    void startScan()
    {
        if (scanning)
            return;

        dataDirectory().createDirectory();
       #if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        if (juce::JUCEApplicationBase::isStandaloneApp()) {
            scanProcess = std::make_unique<ScanProcess>();
            if (!scanProcess->start(known)) {
                scanProcess.reset();
                setStatus(TRANS("Could not start the plugin scan."), true);
                return;
            }
        } else
       #endif
        {
            localScan = std::make_unique<Scan>(known, *formats, scanGuardFile());
        }

        scanning = true;
        picker.setPickerEnabled(false);
        scanButton.setEnabled(false);
        setStatus(TRANS("Scanning installed plugins..."));
        startTimerHz(5);
    }

    void finishScan(const juce::String& message, bool isError)
    {
        stopTimer();
        scanProcess.reset();
        localScan.reset();
        scanning = false;
        picker.setPickerEnabled(true);
        scanButton.setEnabled(true);
        setStatus(message, isError);
    }

    void timerCallback() override
    {
        if (!scanning) {
            stopTimer();
            return;
        }

        if (scanProcess) {
            if (scanProcess->running()) {
                const auto progress = scanProcess->progress();
                setStatus(progress.name.isEmpty()
                              ? TRANS("Scanning installed plugins...")
                              : TRANS("Scanning: ") + progress.name);
                return;
            }
            auto xml = scanProcess->result();
            scanProcess->saveGuard();
            if (!xml || !xml->hasTagName("KNOWNPLUGINS")) {
                finishScan(TRANS("Plugin scan did not finish. Scan again to skip the failing plugin."), true);
                return;
            }
            known.recreateFromXml(*xml);
        } else if (localScan) {
            if (localScan->step([this](const Progress& progress) {
                    setStatus(progress.name.isEmpty()
                                  ? TRANS("Scanning installed plugins...")
                                  : TRANS("Scanning: ") + progress.name);
                })) {
                return;
            }
            removeMissingTypes(known, *formats);
        }

        refreshChoices();
        saveCachedPlugins();
        finishScan(picker.getFilteredCount() == 0
                       ? TRANS("No compatible plugins found.")
                       : juce::String(),
                   false);
    }

    roomstyle::RoomLookAndFeel lookAndFeel;
    std::shared_ptr<juce::AudioPluginFormatManager> formats = std::make_shared<juce::AudioPluginFormatManager>();
    juce::KnownPluginList known;
    std::unique_ptr<ScanProcess> scanProcess;
    std::unique_ptr<Scan> localScan;
    bool allowAllNonInstrumentFormats = false;
    bool scanning = false;
    PickWithFormatsCallback onPick;

    juce::Label titleLabel;
    juce::TextButton scanButton;
    PluginPicker picker;
    juce::Label statusLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InlinePickerPopover)
};

// End-to-end helper that instantiates a plugin asynchronously and installs it
// into a channel insert slot, closing any previous editor window for the
// replaced plugin.
inline void loadIntoInsert(const juce::PluginDescription& description,
                           std::shared_ptr<juce::AudioPluginFormatManager> formats,
                           std::weak_ptr<roompeerreceive::Insert> target,
                           int slotIndex,
                           std::function<void()> onChanged,
                           InlinePickerPopover::DoneCallback done)
{
    auto slot = target.lock();
    if (!slot) {
        if (done)
            done(TRANS("Participant disconnected."));
        return;
    }

    const auto playback = slot->getPlayback();
    if (playback.rate <= 0 || playback.blockSize <= 0) {
        if (done)
            done(TRANS("Audio device stopped."));
        return;
    }

    if (!formats) {
        formats = std::make_shared<juce::AudioPluginFormatManager>();
        formats->addDefaultFormats();
    }

    const auto expected = slot->getPlugin(slotIndex);
    formats->createPluginInstanceAsync(
        description, playback.rate, playback.blockSize,
        [target, formats, slotIndex, expected,
         onChanged = std::move(onChanged),
         done = std::move(done)](std::unique_ptr<juce::AudioPluginInstance> plugin,
                                 const juce::String& error) mutable {
            juce::ignoreUnused(formats);
            auto locked = target.lock();
            if (!locked) {
                if (done)
                    done(TRANS("Participant disconnected."));
                return;
            }
            if (!plugin) {
                if (done)
                    done(error.isNotEmpty() ? error : TRANS("Could not load plugin."));
                return;
            }
            if (locked->getPlugin(slotIndex) != expected) {
                if (done)
                    done(TRANS("The chain changed. Choose the plugin again."));
                return;
            }

            if (expected) {
                juce::SharedResourcePointer<EditorManager> editors;
                editors->closeFor(expected.get());
            }

            if (!locked->install(slotIndex, std::move(plugin))) {
                if (done)
                    done(TRANS(juce::String::fromUTF8("The effect must support this participant\xE2\x80\x99s mono or stereo layout.")));
                return;
            }

            if (onChanged)
                onChanged();
            if (done)
                done({});
        });
}

inline void showChannelInsertPicker(juce::Component& anchor,
                                    std::weak_ptr<roompeerreceive::Insert> target,
                                    int slotIndex,
                                    const juce::String& title,
                                    const juce::String& selectedIdentifier,
                                    std::function<void()> onChanged = {})
{
    InlinePickerPopover::show(
        anchor,
        title,
        false,
        selectedIdentifier,
        [target = std::move(target), slotIndex, onChanged = std::move(onChanged)](
            const juce::PluginDescription& desc,
            std::shared_ptr<juce::AudioPluginFormatManager> formats,
            InlinePickerPopover::DoneCallback done) {
            loadIntoInsert(desc, std::move(formats), target, slotIndex, onChanged, std::move(done));
        },
        TRANS("Insert"));
}

inline void loadPresetIntoInsert(const roomeffectpresets::PresetEntry& entry,
                                 std::weak_ptr<roompeerreceive::Insert> target,
                                 std::function<void()> onChanged = {})
{
    auto preset = roomeffectpresets::loadPreset(entry.file);
    if (!preset || preset->slots.empty())
        return;

    auto slot = target.lock();
    if (!slot)
        return;
    const auto playback = slot->getPlayback();
    if (playback.rate <= 0 || playback.blockSize <= 0)
        return;

    juce::SharedResourcePointer<EditorManager>()->closeForInsert(target);
    slot->clear();
    if (onChanged)
        onChanged();

    struct PresetBatchLoader : std::enable_shared_from_this<PresetBatchLoader>
    {
        roomeffectpresets::ChainPreset preset;
        std::weak_ptr<roompeerreceive::Insert> target;
        roompeerreceive::Insert::Playback playback {};
        std::shared_ptr<juce::AudioPluginFormatManager> formats;
        std::function<void()> onChanged;
        int nextOutIndex = 0;

        void loadNext(size_t index)
        {
            if (index >= preset.slots.size() || nextOutIndex >= roompeerreceive::Insert::capacity)
                return;
            if (target.expired())
                return;
            const auto& snap = preset.slots[index];
            auto self = shared_from_this();
            formats->createPluginInstanceAsync(
                snap.description, playback.rate, playback.blockSize,
                [self, index](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String&) {
                    auto locked = self->target.lock();
                    if (!locked)
                        return;
                    if (plugin && self->nextOutIndex < roompeerreceive::Insert::capacity) {
                        const auto& item = self->preset.slots[index];
                        if (locked->install(self->nextOutIndex, std::move(plugin), item.bypassed, &item.state)) {
                            ++self->nextOutIndex;
                            if (self->onChanged)
                                self->onChanged();
                        }
                    }
                    self->loadNext(index + 1);
                });
        }
    };

    auto loader = std::make_shared<PresetBatchLoader>();
    loader->preset = std::move(*preset);
    loader->target = std::move(target);
    loader->playback = playback;
    loader->formats = std::make_shared<juce::AudioPluginFormatManager>();
    loader->formats->addDefaultFormats();
    loader->onChanged = std::move(onChanged);
    loader->loadNext(0);
}

inline void promptSavePresetForInsert(juce::Component* parent,
                                      std::weak_ptr<roompeerreceive::Insert> target,
                                      const juce::String& suggestedName,
                                      std::function<void()> onSaved = {})
{
    juce::ignoreUnused(parent);
    if (target.expired())
        return;

    auto* alert = new juce::AlertWindow(TRANS("Save Channel Effect Preset"),
                                        TRANS("Enter a name for this effect chain:"),
                                        juce::MessageBoxIconType::NoIcon);
    alert->addTextEditor("name", suggestedName, TRANS("Preset name:"));
    alert->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    alert->enterModalState(true, juce::ModalCallbackFunction::create(
        [alert, target = std::move(target), onSaved = std::move(onSaved)](int result) {
            if (result != 1)
                return;
            const auto name = alert->getTextEditorContents("name").trim();
            if (name.isEmpty())
                return;
            auto locked = target.lock();
            if (!locked)
                return;
            auto preset = roomeffectpresets::captureInsert(*locked, name);
            if (preset.slots.empty())
                return;
            if (roomeffectpresets::savePreset(preset, roomeffectpresets::presetDirectory()) && onSaved)
                onSaved();
        }), true);
}

inline void populatePresetMenu(juce::PopupMenu& menu,
                               std::weak_ptr<roompeerreceive::Insert> target,
                               const juce::String& channelName,
                               juce::Component* ownerComponent,
                               std::function<void()> onChanged,
                               std::function<void()> onOpenPanel = {})
{
    const auto presets = roomeffectpresets::listPresets(roomeffectpresets::presetDirectory());
    auto locked = target.lock();
    const int occupied = locked ? locked->occupiedCount() : 0;
    const auto playback = locked ? locked->getPlayback() : roompeerreceive::Insert::Playback {};
    const bool canLoad = locked && playback.rate > 0 && playback.blockSize > 0;

    if (presets.empty()) {
        menu.addItem(TRANS("No saved presets"), false, false, {});
    } else {
        for (const auto& entry : presets) {
            const auto label = entry.name + " (" + juce::String(entry.slotCount) + ")";
            menu.addItem(label, canLoad, false, [entry, target, onChanged] {
                loadPresetIntoInsert(entry, target, onChanged);
            });
        }
    }

    menu.addSeparator();
    juce::Component::SafePointer<juce::Component> safeOwner(ownerComponent);
    menu.addItem(TRANS("Save Preset..."), occupied > 0, false, [safeOwner, target, channelName, onChanged] {
        promptSavePresetForInsert(safeOwner.getComponent(), target, channelName, onChanged);
    });

    if (!presets.empty()) {
        juce::PopupMenu deleteMenu;
        for (const auto& entry : presets) {
            deleteMenu.addItem(entry.name, true, false, [entry] {
                roomeffectpresets::deletePreset(entry.file);
            });
        }
        menu.addSubMenu(TRANS("Delete Preset"), deleteMenu);
    }

    menu.addSeparator();
    menu.addItem(TRANS("Clear All Inserts"), occupied > 0, false, [target, onChanged] {
        juce::SharedResourcePointer<EditorManager>()->closeForInsert(target);
        if (auto s = target.lock())
            s->clear();
        if (onChanged)
            onChanged();
    });

    if (onOpenPanel)
        menu.addItem(TRANS("Open Presets & Chain Panel..."), true, false, std::move(onOpenPanel));
}

// Inline CallOutBox confirmation for Shared Reverb's 100% wet requirement.
class WetOnlyConfirmPopover final : public juce::Component
{
public:
    static void show(juce::Component& anchor,
                     const juce::String& pluginName,
                     std::function<void()> onOpenEditor,
                     std::function<void()> onConfirmAndHost)
    {
        auto popover = std::make_unique<WetOnlyConfirmPopover>(
            pluginName, std::move(onOpenEditor), std::move(onConfirmAndHost));
        juce::CallOutBox::launchAsynchronously(std::move(popover), anchor.getScreenBounds(), nullptr);
    }

    WetOnlyConfirmPopover(const juce::String& pluginName,
                          std::function<void()> onOpenEditorIn,
                          std::function<void()> onConfirmAndHostIn)
        : onOpenEditor(std::move(onOpenEditorIn)),
          onConfirmAndHost(std::move(onConfirmAndHostIn)),
          startButton(roomstyle::RoomButton::Style::primary)
    {
        setLookAndFeel(&lookAndFeel);

        titleLabel.setText(TRANS("Confirm 100% Wet Reverb"), juce::dontSendNotification);
        titleLabel.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
        titleLabel.setColour(juce::Label::textColourId, roomstyle::textPrimary);
        titleLabel.setJustificationType(juce::Justification::centredLeft);

        bodyLabel.setText(TRANS("Set the reverb plugin to 100% wet (0% dry) so room voices are not doubled."),
                          juce::dontSendNotification);
        bodyLabel.setFont(roomstyle::roomFont(12.0f));
        bodyLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
        bodyLabel.setJustificationType(juce::Justification::topLeft);

        if (pluginName.isNotEmpty()) {
            titleLabel.setTooltip(pluginName);
            bodyLabel.setTooltip(pluginName);
            openEditorButton.setTooltip(pluginName);
        }

        wetToggle.setButtonText(TRANS("Plugin is set to 100% wet"));
        wetToggle.setColour(juce::ToggleButton::textColourId, roomstyle::textPrimary);
        wetToggle.onClick = [this] { startButton.setEnabled(wetToggle.getToggleState()); };

        openEditorButton.setButtonText(TRANS("Open Plugin UI"));
        openEditorButton.onClick = [this] {
            if (onOpenEditor)
                onOpenEditor();
        };

        startButton.setButtonText(TRANS("Start Hosting"));
        startButton.setEnabled(false);
        startButton.onClick = [this] {
            auto callback = onConfirmAndHost;
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
            if (callback)
                callback();
        };

        addAndMakeVisible(titleLabel);
        addAndMakeVisible(bodyLabel);
        addAndMakeVisible(wetToggle);
        addAndMakeVisible(openEditorButton);
        addAndMakeVisible(startButton);

        setSize(290, 156);
    }

    ~WetOnlyConfirmPopover() override
    {
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 12);
        titleLabel.setBounds(area.removeFromTop(22));
        area.removeFromTop(4);
        bodyLabel.setBounds(area.removeFromTop(34));
        area.removeFromTop(6);
        wetToggle.setBounds(area.removeFromTop(24));
        area.removeFromTop(10);

        auto buttons = area.removeFromTop(30);
        const int halfGap = 4;
        const int openW = (buttons.getWidth() - halfGap * 2) / 2;
        openEditorButton.setBounds(buttons.removeFromLeft(openW));
        buttons.removeFromLeft(halfGap * 2);
        startButton.setBounds(buttons);
    }

private:
    roomstyle::RoomLookAndFeel lookAndFeel;
    std::function<void()> onOpenEditor;
    std::function<void()> onConfirmAndHost;

    juce::Label titleLabel;
    juce::Label bodyLabel;
    juce::ToggleButton wetToggle;
    juce::TextButton openEditorButton;
    roomstyle::RoomButton startButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WetOnlyConfirmPopover)
};

} // namespace roomplugins
