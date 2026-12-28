#pragma once

#include "RoomPeerReceiveInsert.h"
#include "RoomPluginScan.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <optional>
#include <vector>

namespace roomeffectpresets
{
struct SlotSnapshot
{
    juce::PluginDescription description;
    juce::MemoryBlock state;
    bool bypassed = false;
};

struct ChainPreset
{
    juce::String name;
    std::vector<SlotSnapshot> slots;
};

struct PresetEntry
{
    juce::String name;
    juce::File file;
    int slotCount = 0;
};

inline juce::File presetDirectory()
{
    return roomplugins::dataDirectory().getChildFile("channel-effect-presets");
}

inline juce::String sanitizeFileName(const juce::String& name)
{
    auto clean = juce::File::createLegalFileName(name.trim());
    clean = clean.replaceCharacters(" /\\:*?\"<>|", "__________");
    while (clean.startsWithChar('.'))
        clean = clean.substring(1);
    clean = clean.trimCharactersAtEnd(". ");
    if (clean.length() > 80)
        clean = clean.substring(0, 80);
    return clean.isNotEmpty() ? clean : juce::String("preset");
}

inline std::unique_ptr<juce::XmlElement> slotToXml(const SlotSnapshot& slot, int index = 0)
{
    auto descXml = slot.description.createXml();
    if (!descXml)
        return nullptr;
    auto elem = std::make_unique<juce::XmlElement>("Slot");
    elem->setAttribute("index", index);
    elem->setAttribute("bypassed", slot.bypassed ? 1 : 0);
    if (slot.state.getSize() > 0)
        elem->setAttribute("state", slot.state.toBase64Encoding());
    elem->addChildElement(descXml.release());
    return elem;
}

inline std::optional<SlotSnapshot> slotFromXml(const juce::XmlElement& elem)
{
    if (!elem.hasTagName("Slot"))
        return std::nullopt;
    const auto* descXml = elem.getChildByName("PLUGIN");
    if (!descXml)
        return std::nullopt;
    SlotSnapshot snapshot;
    if (!snapshot.description.loadFromXml(*descXml))
        return std::nullopt;
    snapshot.bypassed = elem.getBoolAttribute("bypassed", false);
    const auto encoded = elem.getStringAttribute("state");
    if (encoded.isNotEmpty())
        snapshot.state.fromBase64Encoding(encoded);
    return snapshot;
}

inline juce::String slotsToXmlString(const std::vector<SlotSnapshot>& slots, const juce::String& rootTag = "ReceiveInsert")
{
    juce::XmlElement root(rootTag);
    root.setAttribute("version", 1);
    int idx = 0;
    for (const auto& slot : slots) {
        if (idx >= roompeerreceive::Insert::capacity)
            break;
        if (auto slotXml = slotToXml(slot, idx)) {
            root.addChildElement(slotXml.release());
            ++idx;
        }
    }
    return root.toString();
}

inline std::vector<SlotSnapshot> slotsFromXmlString(const juce::String& text)
{
    std::vector<SlotSnapshot> slots;
    if (text.isEmpty())
        return slots;
    auto root = juce::parseXML(text);
    if (!root)
        return slots;
    for (auto* child : root->getChildWithTagNameIterator("Slot")) {
        if ((int)slots.size() >= roompeerreceive::Insert::capacity)
            break;
        if (auto slot = slotFromXml(*child))
            slots.push_back(std::move(*slot));
    }
    return slots;
}

template <typename Map, typename TimeFn>
inline void evictLeastRecentlyUsed(Map& map, size_t maxEntries, TimeFn&& timeOf)
{
    while (map.size() > maxEntries) {
        auto oldest = map.begin();
        for (auto it = map.begin(); it != map.end(); ++it) {
            if (timeOf(*it) < timeOf(*oldest))
                oldest = it;
        }
        map.erase(oldest);
    }
}

inline std::unique_ptr<juce::XmlElement> chainToXml(const ChainPreset& preset)
{
    auto root = std::make_unique<juce::XmlElement>("ChannelEffectPreset");
    root->setAttribute("version", 1);
    root->setAttribute("name", preset.name.trim());
    int idx = 0;
    for (const auto& slot : preset.slots) {
        if (idx >= roompeerreceive::Insert::capacity)
            break;
        if (auto slotXml = slotToXml(slot, idx)) {
            root->addChildElement(slotXml.release());
            ++idx;
        }
    }
    return root;
}

inline std::optional<ChainPreset> chainFromXml(const juce::XmlElement& root)
{
    if (!root.hasTagName("ChannelEffectPreset"))
        return std::nullopt;
    ChainPreset preset;
    preset.name = root.getStringAttribute("name").trim();
    if (preset.name.isEmpty())
        return std::nullopt;
    for (auto* child : root.getChildWithTagNameIterator("Slot")) {
        if ((int)preset.slots.size() >= roompeerreceive::Insert::capacity)
            break;
        if (auto slot = slotFromXml(*child))
            preset.slots.push_back(std::move(*slot));
    }
    return preset;
}

inline std::vector<PresetEntry> listPresets(const juce::File& dir = presetDirectory())
{
    std::vector<PresetEntry> entries;
    if (!dir.isDirectory())
        return entries;
    for (const auto& file : dir.findChildFiles(juce::File::findFiles, false, "*.xml")) {
        auto xml = juce::parseXML(file);
        if (!xml || !xml->hasTagName("ChannelEffectPreset"))
            continue;
        const auto name = xml->getStringAttribute("name").trim();
        if (name.isEmpty())
            continue;
        int count = 0;
        for (auto* child : xml->getChildWithTagNameIterator("Slot")) {
            juce::ignoreUnused(child);
            ++count;
        }
        entries.push_back({ name, file, count });
    }
    std::sort(entries.begin(), entries.end(), [](const PresetEntry& a, const PresetEntry& b) {
        return a.name.compareIgnoreCase(b.name) < 0;
    });
    return entries;
}

inline juce::File findPresetFileByName(const juce::File& dir, const juce::String& name)
{
    const auto trimmed = name.trim();
    if (trimmed.isEmpty() || !dir.isDirectory())
        return {};
    for (const auto& entry : listPresets(dir)) {
        if (entry.name.equalsIgnoreCase(trimmed))
            return entry.file;
    }
    return {};
}

inline bool savePreset(const ChainPreset& preset, const juce::File& dir = presetDirectory())
{
    const auto trimmed = preset.name.trim();
    if (trimmed.isEmpty())
        return false;
    if (!dir.isDirectory() && !dir.createDirectory())
        return false;
    auto xml = chainToXml(preset);
    if (!xml)
        return false;

    auto target = findPresetFileByName(dir, trimmed);
    if (!target.existsAsFile()) {
        const auto base = sanitizeFileName(trimmed);
        target = dir.getChildFile(base + ".xml");
        int suffix = 2;
        while (target.existsAsFile()) {
            target = dir.getChildFile(base + "-" + juce::String(suffix) + ".xml");
            ++suffix;
        }
    }
    return xml->writeTo(target);
}

inline std::optional<ChainPreset> loadPreset(const juce::File& file)
{
    if (!file.existsAsFile())
        return std::nullopt;
    auto xml = juce::parseXML(file);
    if (!xml)
        return std::nullopt;
    return chainFromXml(*xml);
}

inline bool deletePreset(const juce::File& file)
{
    return file.existsAsFile() && file.deleteFile();
}

inline ChainPreset captureInsert(const roompeerreceive::Insert& insert, const juce::String& name)
{
    ChainPreset preset;
    preset.name = name.trim();
    const auto slots = insert.getSlots();
    for (const auto& item : slots) {
        if (!item.plugin)
            continue;
        SlotSnapshot snap;
        snap.description = item.plugin->getPluginDescription();
        item.plugin->getStateInformation(snap.state);
        snap.bypassed = item.bypassed;
        preset.slots.push_back(std::move(snap));
    }
    return preset;
}
}
