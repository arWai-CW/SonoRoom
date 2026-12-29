// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <cctype>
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

inline std::string trim(const std::string& input)
{
    size_t first = 0;
    while (first < input.size() && std::isspace(static_cast<unsigned char>(input[first])))
        ++first;
    size_t last = input.size();
    while (last > first && std::isspace(static_cast<unsigned char>(input[last - 1])))
        --last;
    return input.substr(first, last - first);
}

inline std::string sanitizeFileName(const std::string& name)
{
    std::string out;
    const auto trimmed = trim(name);
    out.reserve(trimmed.size());
    for (unsigned char ch : trimmed) {
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|' || ch == ' ') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    while (!out.empty() && out.front() == '.')
        out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == ' '))
        out.pop_back();
    if (out.size() > 80)
        out.resize(80);
    return out.empty() ? std::string("preset") : out;
}

inline std::string escapeXmlAttr(const std::string& raw)
{
    std::string out;
    out.reserve(raw.size() + 8);
    for (char ch : raw) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

inline std::string unescapeXmlAttr(const std::string& escaped)
{
    std::string out;
    out.reserve(escaped.size());
    for (size_t i = 0; i < escaped.size(); ++i) {
        if (escaped[i] == '&') {
            if (escaped.compare(i, 5, "&amp;") == 0) {
                out.push_back('&');
                i += 4;
            } else if (escaped.compare(i, 4, "&lt;") == 0) {
                out.push_back('<');
                i += 3;
            } else if (escaped.compare(i, 4, "&gt;") == 0) {
                out.push_back('>');
                i += 3;
            } else if (escaped.compare(i, 6, "&quot;") == 0) {
                out.push_back('"');
                i += 5;
            } else if (escaped.compare(i, 6, "&apos;") == 0) {
                out.push_back('\'');
                i += 5;
            } else {
                out.push_back('&');
            }
        } else {
            out.push_back(escaped[i]);
        }
    }
    return out;
}

inline std::string extractXmlAttr(const std::string& tag, const std::string& attrName)
{
    const std::string key = attrName + "=\"";
    size_t pos = tag.find(key);
    if (pos == std::string::npos)
        return {};
    // Ensure we matched a whole attribute name (preceded by whitespace)
    if (pos > 0 && !std::isspace(static_cast<unsigned char>(tag[pos - 1]))) {
        const auto spaced = tag.find(" " + key);
        if (spaced == std::string::npos)
            return {};
        pos = spaced + 1;
    }
    pos += key.size();
    const size_t end = tag.find('"', pos);
    if (end == std::string::npos)
        return {};
    return unescapeXmlAttr(tag.substr(pos, end - pos));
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
