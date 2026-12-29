// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace roommixsnapshot
{
constexpr int kFormatVersion = 1;
constexpr int kNumVcaGroups = 4;
constexpr const char* kDirectoryName = "MixSnapshots";
constexpr const char* kRootTag = "MixSnapshot";
constexpr const char* kPeerTag = "Peer";
constexpr const char* kSelfTag = "Self";
constexpr const char* kBusesTag = "Buses";
constexpr const char* kVcaTag = "Vca";

struct PeerMixEntry {
    std::string userName;
    float levelGain = 1.0f;
    float pan = 0.0f;
    bool muted = false;
    bool soloed = false;
    int sharedReverbTapMode = 0;
    float sharedAux2SendGain = 0.0f;
    int vcaGroup = -1;

    bool operator==(const PeerMixEntry& other) const noexcept
    {
        return userName == other.userName && std::fabs(levelGain - other.levelGain) < 1e-5f &&
               std::fabs(pan - other.pan) < 1e-5f && muted == other.muted && soloed == other.soloed &&
               sharedReverbTapMode == other.sharedReverbTapMode &&
               std::fabs(sharedAux2SendGain - other.sharedAux2SendGain) < 1e-5f && vcaGroup == other.vcaGroup;
    }
    bool operator!=(const PeerMixEntry& other) const noexcept { return !(*this == other); }
};

struct SelfMixEntry {
    float streamGain = 1.0f;
    float streamPan = 0.0f;
    bool streamMuted = false;
    bool streamAudition = false;
    int streamVcaGroup = -1;
    float sharedAux2SendGain = 0.0f;

    bool operator==(const SelfMixEntry& other) const noexcept
    {
        return std::fabs(streamGain - other.streamGain) < 1e-5f && std::fabs(streamPan - other.streamPan) < 1e-5f &&
               streamMuted == other.streamMuted && streamAudition == other.streamAudition &&
               streamVcaGroup == other.streamVcaGroup &&
               std::fabs(sharedAux2SendGain - other.sharedAux2SendGain) < 1e-5f;
    }
    bool operator!=(const SelfMixEntry& other) const noexcept { return !(*this == other); }
};

struct BusMixEntry {
    float sharedReverbLevel = 0.25f;
    bool sharedReverbHearEnabled = true;
    bool sharedReverbSendMuted = false;
    bool sharedReverbBypassed = false;
    bool sharedReverbPreFader = false;
    float sharedAux2ReturnGain = 1.0f;
    bool sharedAux2Muted = false;
    bool sharedAux2Soloed = false;
    bool sharedAux2Bypassed = false;
    bool sharedAux2ToMonitor = true;
    bool sharedAux2ToStream = true;

    bool operator==(const BusMixEntry& other) const noexcept
    {
        return std::fabs(sharedReverbLevel - other.sharedReverbLevel) < 1e-5f &&
               sharedReverbHearEnabled == other.sharedReverbHearEnabled &&
               sharedReverbSendMuted == other.sharedReverbSendMuted &&
               sharedReverbBypassed == other.sharedReverbBypassed &&
               sharedReverbPreFader == other.sharedReverbPreFader &&
               std::fabs(sharedAux2ReturnGain - other.sharedAux2ReturnGain) < 1e-5f &&
               sharedAux2Muted == other.sharedAux2Muted && sharedAux2Soloed == other.sharedAux2Soloed &&
               sharedAux2Bypassed == other.sharedAux2Bypassed && sharedAux2ToMonitor == other.sharedAux2ToMonitor &&
               sharedAux2ToStream == other.sharedAux2ToStream;
    }
    bool operator!=(const BusMixEntry& other) const noexcept { return !(*this == other); }
};

struct VcaMixEntry {
    std::array<float, kNumVcaGroups> gains = {1.0f, 1.0f, 1.0f, 1.0f};
    std::array<bool, kNumVcaGroups> mutes = {false, false, false, false};

    bool operator==(const VcaMixEntry& other) const noexcept
    {
        for (int i = 0; i < kNumVcaGroups; ++i) {
            if (std::fabs(gains[static_cast<size_t>(i)] - other.gains[static_cast<size_t>(i)]) >= 1e-5f)
                return false;
            if (mutes[static_cast<size_t>(i)] != other.mutes[static_cast<size_t>(i)])
                return false;
        }
        return true;
    }
    bool operator!=(const VcaMixEntry& other) const noexcept { return !(*this == other); }
};

struct MixSnapshotData {
    int version = kFormatVersion;
    std::string name;
    std::string roomHint;
    int64_t savedAtEpochMs = 0;
    std::vector<PeerMixEntry> peers;
    SelfMixEntry self;
    BusMixEntry buses;
    VcaMixEntry vca;

    bool operator==(const MixSnapshotData& other) const noexcept
    {
        return version == other.version && name == other.name && roomHint == other.roomHint &&
               savedAtEpochMs == other.savedAtEpochMs && peers == other.peers && self == other.self &&
               buses == other.buses && vca == other.vca;
    }
    bool operator!=(const MixSnapshotData& other) const noexcept { return !(*this == other); }
};

struct MatchResult {
    std::vector<std::string> matched;
    std::vector<std::string> missingInRoom;
    std::vector<std::string> extraInRoom;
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
    return out.empty() ? std::string("snapshot") : out;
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
    size_t pos = 0;
    while (true) {
        pos = tag.find(key, pos);
        if (pos == std::string::npos)
            return {};
        // Require a whole attribute name (start of string or preceded by whitespace).
        if (pos == 0 || std::isspace(static_cast<unsigned char>(tag[pos - 1])))
            break;
        pos += 1;
    }
    pos += key.size();
    const size_t end = tag.find('"', pos);
    if (end == std::string::npos)
        return {};
    return unescapeXmlAttr(tag.substr(pos, end - pos));
}

inline float clampFloat(float value, float minVal, float maxVal, float fallback) noexcept
{
    if (!std::isfinite(value))
        return fallback;
    return std::clamp(value, minVal, maxVal);
}

inline int clampVcaGroup(int group) noexcept
{
    return (group >= 0 && group < kNumVcaGroups) ? group : -1;
}

inline float parseFloatAttr(const std::string& tag, const std::string& attr, float minVal, float maxVal, float fallback)
{
    const std::string raw = extractXmlAttr(tag, attr);
    if (raw.empty())
        return fallback;
    try {
        std::istringstream iss(raw);
        iss.imbue(std::locale::classic());
        float val = fallback;
        if (!(iss >> val))
            return fallback;
        return clampFloat(val, minVal, maxVal, fallback);
    } catch (...) {
        return fallback;
    }
}

inline int parseIntAttr(const std::string& tag, const std::string& attr, int minVal, int maxVal, int fallback)
{
    const std::string raw = extractXmlAttr(tag, attr);
    if (raw.empty())
        return fallback;
    try {
        return std::clamp(std::stoi(raw), minVal, maxVal);
    } catch (...) {
        return fallback;
    }
}

inline int64_t parseInt64Attr(const std::string& tag, const std::string& attr, int64_t fallback)
{
    const std::string raw = extractXmlAttr(tag, attr);
    if (raw.empty())
        return fallback;
    try {
        return static_cast<int64_t>(std::stoll(raw));
    } catch (...) {
        return fallback;
    }
}

inline bool parseBoolAttr(const std::string& tag, const std::string& attr, bool fallback)
{
    const std::string raw = extractXmlAttr(tag, attr);
    if (raw.empty())
        return fallback;
    if (raw == "1" || raw == "true" || raw == "TRUE")
        return true;
    if (raw == "0" || raw == "false" || raw == "FALSE")
        return false;
    return fallback;
}

inline std::string serializeXml(const MixSnapshotData& data)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss.precision(6);

    oss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    oss << "<" << kRootTag << " version=\"" << std::max(1, data.version) << "\""
        << " name=\"" << escapeXmlAttr(trim(data.name)) << "\""
        << " roomHint=\"" << escapeXmlAttr(data.roomHint) << "\""
        << " savedAtEpochMs=\"" << data.savedAtEpochMs << "\">\n";

    oss << "  <" << kSelfTag << " streamGain=\"" << clampFloat(data.self.streamGain, 0.0f, 2.0f, 1.0f) << "\""
        << " streamPan=\"" << clampFloat(data.self.streamPan, -1.0f, 1.0f, 0.0f) << "\""
        << " streamMuted=\"" << (data.self.streamMuted ? "1" : "0") << "\""
        << " streamAudition=\"" << (data.self.streamAudition ? "1" : "0") << "\""
        << " streamVcaGroup=\"" << clampVcaGroup(data.self.streamVcaGroup) << "\""
        << " sharedAux2SendGain=\"" << clampFloat(data.self.sharedAux2SendGain, 0.0f, 2.0f, 0.0f) << "\"/>\n";

    oss << "  <" << kBusesTag << " sharedReverbLevel=\"" << clampFloat(data.buses.sharedReverbLevel, 0.0f, 1.0f, 0.25f)
        << "\""
        << " sharedReverbHearEnabled=\"" << (data.buses.sharedReverbHearEnabled ? "1" : "0") << "\""
        << " sharedReverbSendMuted=\"" << (data.buses.sharedReverbSendMuted ? "1" : "0") << "\""
        << " sharedReverbBypassed=\"" << (data.buses.sharedReverbBypassed ? "1" : "0") << "\""
        << " sharedReverbPreFader=\"" << (data.buses.sharedReverbPreFader ? "1" : "0") << "\""
        << " sharedAux2ReturnGain=\"" << clampFloat(data.buses.sharedAux2ReturnGain, 0.0f, 2.0f, 1.0f) << "\""
        << " sharedAux2Muted=\"" << (data.buses.sharedAux2Muted ? "1" : "0") << "\""
        << " sharedAux2Soloed=\"" << (data.buses.sharedAux2Soloed ? "1" : "0") << "\""
        << " sharedAux2Bypassed=\"" << (data.buses.sharedAux2Bypassed ? "1" : "0") << "\""
        << " sharedAux2ToMonitor=\"" << (data.buses.sharedAux2ToMonitor ? "1" : "0") << "\""
        << " sharedAux2ToStream=\"" << (data.buses.sharedAux2ToStream ? "1" : "0") << "\"/>\n";

    oss << "  <" << kVcaTag;
    for (int i = 0; i < kNumVcaGroups; ++i) {
        const auto idx = static_cast<size_t>(i);
        oss << " g" << i << "=\"" << clampFloat(data.vca.gains[idx], 0.0f, 2.0f, 1.0f) << "\""
            << " m" << i << "=\"" << (data.vca.mutes[idx] ? "1" : "0") << "\"";
    }
    oss << "/>\n";

    for (const auto& peer : data.peers) {
        if (peer.userName.empty())
            continue;
        oss << "  <" << kPeerTag << " userName=\"" << escapeXmlAttr(peer.userName) << "\""
            << " levelGain=\"" << clampFloat(peer.levelGain, 0.0f, 2.0f, 1.0f) << "\""
            << " pan=\"" << clampFloat(peer.pan, -1.0f, 1.0f, 0.0f) << "\""
            << " muted=\"" << (peer.muted ? "1" : "0") << "\""
            << " soloed=\"" << (peer.soloed ? "1" : "0") << "\""
            << " sharedReverbTapMode=\"" << std::clamp(peer.sharedReverbTapMode, 0, 2) << "\""
            << " sharedAux2SendGain=\"" << clampFloat(peer.sharedAux2SendGain, 0.0f, 2.0f, 0.0f) << "\""
            << " vcaGroup=\"" << clampVcaGroup(peer.vcaGroup) << "\"/>\n";
    }

    oss << "</" << kRootTag << ">\n";
    return oss.str();
}

inline bool deserializeXml(const std::string& xml, MixSnapshotData& outData)
{
    outData = {};
    const std::string rootOpen = std::string("<") + kRootTag;
    const size_t rootStart = xml.find(rootOpen);
    if (rootStart == std::string::npos)
        return false;
    const size_t rootTagEnd = xml.find('>', rootStart);
    if (rootTagEnd == std::string::npos)
        return false;

    const std::string rootHeader = xml.substr(rootStart, rootTagEnd - rootStart + 1);
    outData.version = std::max(1, parseIntAttr(rootHeader, "version", 1, 1000, kFormatVersion));
    outData.name = trim(extractXmlAttr(rootHeader, "name"));
    if (outData.name.empty())
        return false;
    outData.roomHint = extractXmlAttr(rootHeader, "roomHint");
    outData.savedAtEpochMs = std::max<int64_t>(0, parseInt64Attr(rootHeader, "savedAtEpochMs", 0));

    const auto findSelfClosingTag = [&](const char* tagName, size_t searchFrom) -> std::string {
        const std::string open = std::string("<") + tagName + " ";
        const size_t start = xml.find(open, searchFrom);
        if (start == std::string::npos)
            return {};
        const size_t end = xml.find("/>", start);
        if (end == std::string::npos)
            return {};
        return xml.substr(start, end - start + 2);
    };

    const std::string selfTag = findSelfClosingTag(kSelfTag, rootTagEnd + 1);
    if (!selfTag.empty()) {
        outData.self.streamGain = parseFloatAttr(selfTag, "streamGain", 0.0f, 2.0f, 1.0f);
        outData.self.streamPan = parseFloatAttr(selfTag, "streamPan", -1.0f, 1.0f, 0.0f);
        outData.self.streamMuted = parseBoolAttr(selfTag, "streamMuted", false);
        outData.self.streamAudition = parseBoolAttr(selfTag, "streamAudition", false);
        outData.self.streamVcaGroup = clampVcaGroup(parseIntAttr(selfTag, "streamVcaGroup", -100, 100, -1));
        outData.self.sharedAux2SendGain = parseFloatAttr(selfTag, "sharedAux2SendGain", 0.0f, 2.0f, 0.0f);
    }

    const std::string busesTag = findSelfClosingTag(kBusesTag, rootTagEnd + 1);
    if (!busesTag.empty()) {
        outData.buses.sharedReverbLevel = parseFloatAttr(busesTag, "sharedReverbLevel", 0.0f, 1.0f, 0.25f);
        outData.buses.sharedReverbHearEnabled = parseBoolAttr(busesTag, "sharedReverbHearEnabled", true);
        outData.buses.sharedReverbSendMuted = parseBoolAttr(busesTag, "sharedReverbSendMuted", false);
        outData.buses.sharedReverbBypassed = parseBoolAttr(busesTag, "sharedReverbBypassed", false);
        outData.buses.sharedReverbPreFader = parseBoolAttr(busesTag, "sharedReverbPreFader", false);
        outData.buses.sharedAux2ReturnGain = parseFloatAttr(busesTag, "sharedAux2ReturnGain", 0.0f, 2.0f, 1.0f);
        outData.buses.sharedAux2Muted = parseBoolAttr(busesTag, "sharedAux2Muted", false);
        outData.buses.sharedAux2Soloed = parseBoolAttr(busesTag, "sharedAux2Soloed", false);
        outData.buses.sharedAux2Bypassed = parseBoolAttr(busesTag, "sharedAux2Bypassed", false);
        outData.buses.sharedAux2ToMonitor = parseBoolAttr(busesTag, "sharedAux2ToMonitor", true);
        outData.buses.sharedAux2ToStream = parseBoolAttr(busesTag, "sharedAux2ToStream", true);
    }

    const std::string vcaTag = findSelfClosingTag(kVcaTag, rootTagEnd + 1);
    if (!vcaTag.empty()) {
        for (int i = 0; i < kNumVcaGroups; ++i) {
            const auto idx = static_cast<size_t>(i);
            const std::string idxStr = std::to_string(i);
            outData.vca.gains[idx] = parseFloatAttr(vcaTag, "g" + idxStr, 0.0f, 2.0f, 1.0f);
            outData.vca.mutes[idx] = parseBoolAttr(vcaTag, "m" + idxStr, false);
        }
    }

    const std::string peerOpen = std::string("<") + kPeerTag + " ";
    size_t pos = rootTagEnd + 1;
    while (true) {
        const size_t start = xml.find(peerOpen, pos);
        if (start == std::string::npos)
            break;
        const size_t end = xml.find("/>", start);
        if (end == std::string::npos)
            return false;
        const std::string tag = xml.substr(start, end - start + 2);
        PeerMixEntry peer;
        peer.userName = extractXmlAttr(tag, "userName");
        if (!peer.userName.empty()) {
            peer.levelGain = parseFloatAttr(tag, "levelGain", 0.0f, 2.0f, 1.0f);
            peer.pan = parseFloatAttr(tag, "pan", -1.0f, 1.0f, 0.0f);
            peer.muted = parseBoolAttr(tag, "muted", false);
            peer.soloed = parseBoolAttr(tag, "soloed", false);
            peer.sharedReverbTapMode = parseIntAttr(tag, "sharedReverbTapMode", 0, 2, 0);
            peer.sharedAux2SendGain = parseFloatAttr(tag, "sharedAux2SendGain", 0.0f, 2.0f, 0.0f);
            peer.vcaGroup = clampVcaGroup(parseIntAttr(tag, "vcaGroup", -100, 100, -1));
            outData.peers.push_back(std::move(peer));
        }
        pos = end + 2;
    }

    return true;
}

inline MatchResult matchPeers(const MixSnapshotData& data, const std::vector<std::string>& presentUsers)
{
    MatchResult result;
    std::set<std::string> presentSet;
    for (const auto& u : presentUsers) {
        if (!u.empty())
            presentSet.insert(u);
    }

    std::set<std::string> snapshotSet;
    for (const auto& peer : data.peers) {
        if (peer.userName.empty() || !snapshotSet.insert(peer.userName).second)
            continue;
        if (presentSet.count(peer.userName) > 0)
            result.matched.push_back(peer.userName);
        else
            result.missingInRoom.push_back(peer.userName);
    }

    std::set<std::string> seenPresent;
    for (const auto& u : presentUsers) {
        if (u.empty() || !seenPresent.insert(u).second)
            continue;
        if (snapshotSet.count(u) == 0)
            result.extraInRoom.push_back(u);
    }

    return result;
}

} // namespace roommixsnapshot
