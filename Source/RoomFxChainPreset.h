// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include "RoomXmlHelpers.h"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace roomfxchain
{
constexpr int kMaxSlots = 8;
constexpr int kFormatVersion = 1;
constexpr const char* kDirectoryName = "FxChainPresets";
constexpr const char* kRootTag = "FxChainPreset";
constexpr const char* kSlotTag = "Slot";

struct FxSlotData {
    std::string pluginXml;
    std::string stateBase64;
    bool bypassed = false;

    bool operator==(const FxSlotData& other) const noexcept
    {
        return bypassed == other.bypassed && pluginXml == other.pluginXml && stateBase64 == other.stateBase64;
    }
    bool operator!=(const FxSlotData& other) const noexcept { return !(*this == other); }
};

struct FxChainPresetData {
    int version = kFormatVersion;
    std::string name;
    std::vector<FxSlotData> slots;

    bool operator==(const FxChainPresetData& other) const noexcept
    {
        return version == other.version && name == other.name && slots == other.slots;
    }
    bool operator!=(const FxChainPresetData& other) const noexcept { return !(*this == other); }
};

using roomxml::escapeXmlAttr;
using roomxml::extractXmlAttr;
using roomxml::trim;
using roomxml::unescapeXmlAttr;

inline std::string sanitizeFileName(const std::string& name)
{
    return roomxml::sanitizeFileName(name, "preset");
}

inline std::string serializeXml(const FxChainPresetData& preset)
{
    std::ostringstream oss;
    oss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    oss << "<" << kRootTag << " version=\"" << preset.version << "\"" << " name=\"" << escapeXmlAttr(trim(preset.name))
        << "\">\n";

    int index = 0;
    for (const auto& slot : preset.slots) {
        if (index >= kMaxSlots)
            break;
        oss << "  <" << kSlotTag << " index=\"" << index << "\"" << " bypassed=\"" << (slot.bypassed ? "1" : "0")
            << "\"" << " state=\"" << escapeXmlAttr(slot.stateBase64) << "\"" << " pluginXml=\""
            << escapeXmlAttr(slot.pluginXml) << "\"/>\n";
        ++index;
    }
    oss << "</" << kRootTag << ">\n";
    return oss.str();
}

inline bool deserializeXml(const std::string& xml, FxChainPresetData& out)
{
    out = {};
    const std::string rootOpen = std::string("<") + kRootTag;
    const size_t rootStart = xml.find(rootOpen);
    if (rootStart == std::string::npos)
        return false;
    const size_t rootTagEnd = xml.find('>', rootStart);
    if (rootTagEnd == std::string::npos)
        return false;

    const std::string rootHeader = xml.substr(rootStart, rootTagEnd - rootStart + 1);
    const std::string verStr = extractXmlAttr(rootHeader, "version");
    if (verStr.empty()) {
        out.version = kFormatVersion;
    } else {
        try {
            size_t parsedChars = 0;
            const int parsedVer = std::stoi(verStr, &parsedChars);
            if (parsedChars != verStr.size())
                return false;
            out.version = std::max(1, parsedVer);
        } catch (const std::exception&) {
            return false;
        }
    }
    out.name = trim(extractXmlAttr(rootHeader, "name"));
    if (out.name.empty())
        return false;

    const std::string slotOpen = std::string("<") + kSlotTag + " ";
    size_t pos = rootTagEnd + 1;
    while (static_cast<int>(out.slots.size()) < kMaxSlots) {
        const size_t start = xml.find(slotOpen, pos);
        if (start == std::string::npos)
            break;
        const size_t end = xml.find("/>", start);
        if (end == std::string::npos)
            return false;
        const std::string slotTag = xml.substr(start, end - start + 2);
        FxSlotData slot;
        const std::string bypassStr = extractXmlAttr(slotTag, "bypassed");
        slot.bypassed = (bypassStr == "1" || bypassStr == "true");
        slot.stateBase64 = extractXmlAttr(slotTag, "state");
        slot.pluginXml = extractXmlAttr(slotTag, "pluginXml");
        if (!slot.pluginXml.empty())
            out.slots.push_back(std::move(slot));
        pos = end + 2;
    }
    return true;
}

} // namespace roomfxchain
