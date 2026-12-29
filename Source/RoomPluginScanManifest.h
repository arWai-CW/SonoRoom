// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#else
#include <process.h>
#endif

namespace roompluginmanifest
{

inline constexpr const char* kManifestHeader = "SONOROOM_PLUGIN_MANIFEST_V1";
inline constexpr uint64_t kMaxManifestFileBytes = 32u * 1024u * 1024u;

struct Entry
{
    std::string path;
    int64_t mtimeSeconds = 0;
    uint64_t sizeBytes = 0;

    bool operator==(const Entry& other) const noexcept
    {
        return path == other.path && mtimeSeconds == other.mtimeSeconds && sizeBytes == other.sizeBytes;
    }

    bool operator!=(const Entry& other) const noexcept { return !(*this == other); }
};

namespace detail
{

struct StatInfo
{
    bool exists = false;
    bool isDirectory = false;
    bool isRegularFile = false;
    int64_t mtimeSeconds = 0;
    uint64_t sizeBytes = 0;
};

inline StatInfo statPath(const std::string& path)
{
    StatInfo info;
    if (path.empty())
        return info;

#if !defined(_WIN32)
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0)
        return info;
    info.exists = true;
    info.isDirectory = S_ISDIR(st.st_mode);
    info.isRegularFile = S_ISREG(st.st_mode);
    info.mtimeSeconds = static_cast<int64_t>(st.st_mtime);
    info.sizeBytes = info.isRegularFile && st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0u;
#else
    std::error_code ec;
    const std::filesystem::path p(path);
    const auto status = std::filesystem::status(p, ec);
    if (ec || !std::filesystem::exists(status))
        return info;
    info.exists = true;
    info.isDirectory = std::filesystem::is_directory(status);
    info.isRegularFile = std::filesystem::is_regular_file(status);
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (!ec) {
        const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        info.mtimeSeconds =
            static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count());
    }
    if (info.isRegularFile) {
        const auto sz = std::filesystem::file_size(p, ec);
        if (!ec)
            info.sizeBytes = static_cast<uint64_t>(sz);
    }
#endif
    return info;
}

inline void accumulateDirectoryFiles(const std::filesystem::path& dir, int64_t& maxMtime, uint64_t& totalSize)
{
    const auto dirStat = statPath(dir.string());
    if (!dirStat.exists || !dirStat.isDirectory)
        return;
    maxMtime = std::max(maxMtime, dirStat.mtimeSeconds);

    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec)
            break;
        const auto itemStat = statPath(item.path().string());
        if (!itemStat.exists)
            continue;
        maxMtime = std::max(maxMtime, itemStat.mtimeSeconds);
        if (itemStat.isRegularFile)
            totalSize += itemStat.sizeBytes;
    }
}

inline bool endsWith(const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline std::string escapeField(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    for (char ch : input) {
        switch (ch) {
        case '\\':
            out += "\\\\";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

inline bool unescapeField(const std::string& input, std::string& out)
{
    out.clear();
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const char ch = input[i];
        if (ch == '\\') {
            if (i + 1 >= input.size())
                return false;
            const char next = input[++i];
            switch (next) {
            case '\\':
                out.push_back('\\');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            default:
                return false;
            }
        } else if (ch == '\t' || ch == '\n' || ch == '\r') {
            return false;
        } else {
            out.push_back(ch);
        }
    }
    return true;
}

inline bool parseInt64(const std::string& text, int64_t& value)
{
    if (text.empty())
        return false;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto res = std::from_chars(begin, end, value);
    return res.ec == std::errc() && res.ptr == end;
}

inline bool parseUint64(const std::string& text, uint64_t& value)
{
    if (text.empty())
        return false;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto res = std::from_chars(begin, end, value);
    return res.ec == std::errc() && res.ptr == end;
}

inline std::string currentProcessIdString()
{
#if !defined(_WIN32)
    return std::to_string(static_cast<long long>(::getpid()));
#else
    return std::to_string(::_getpid());
#endif
}

} // namespace detail

// Computes a deterministic fingerprint for a plugin file or bundle directory.
// For macOS (.vst3 / .component) and Linux (.vst3) bundles, folds top-level entries,
// Contents/Info.plist, Contents/MacOS/*, and Contents/*-linux/* so in-place bundle
// binary updates are detected even when the outer bundle directory mtime is unchanged.
inline std::optional<Entry> fingerprintPath(const std::string& path)
{
    const auto rootStat = detail::statPath(path);
    if (!rootStat.exists)
        return std::nullopt;

    Entry entry;
    entry.path = path;
    entry.mtimeSeconds = rootStat.mtimeSeconds;

    if (rootStat.isRegularFile) {
        entry.sizeBytes = rootStat.sizeBytes;
        return entry;
    }

    if (!rootStat.isDirectory)
        return std::nullopt;

    int64_t maxMtime = rootStat.mtimeSeconds;
    uint64_t totalSize = 0;

    const std::filesystem::path rootPath(path);
    detail::accumulateDirectoryFiles(rootPath, maxMtime, totalSize);

    const auto contentsPath = rootPath / "Contents";
    const auto contentsStat = detail::statPath(contentsPath.string());
    if (contentsStat.exists && contentsStat.isDirectory) {
        maxMtime = std::max(maxMtime, contentsStat.mtimeSeconds);

        const auto plistPath = contentsPath / "Info.plist";
        const auto plistStat = detail::statPath(plistPath.string());
        if (plistStat.exists) {
            maxMtime = std::max(maxMtime, plistStat.mtimeSeconds);
            if (plistStat.isRegularFile)
                totalSize += plistStat.sizeBytes;
        }

        detail::accumulateDirectoryFiles(contentsPath / "MacOS", maxMtime, totalSize);

        std::error_code ec;
        for (const auto& item : std::filesystem::directory_iterator(
                 contentsPath, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec)
                break;
            if (detail::endsWith(item.path().filename().string(), "-linux"))
                detail::accumulateDirectoryFiles(item.path(), maxMtime, totalSize);
        }
    }

    entry.mtimeSeconds = maxMtime;
    entry.sizeBytes = totalSize;
    return entry;
}

class Manifest
{
public:
    void record(const Entry& entry)
    {
        if (!entry.path.empty())
            map[entry.path] = entry;
    }

    bool recordPath(const std::string& path)
    {
        auto fp = fingerprintPath(path);
        if (!fp)
            return false;
        map[path] = std::move(*fp);
        return true;
    }

    std::optional<Entry> get(const std::string& path) const
    {
        const auto it = map.find(path);
        if (it == map.end())
            return std::nullopt;
        return it->second;
    }

    bool isUnchanged(const std::string& path) const
    {
        const auto it = map.find(path);
        if (it == map.end())
            return false;
        const auto current = fingerprintPath(path);
        if (!current)
            return false;
        return current->mtimeSeconds == it->second.mtimeSeconds && current->sizeBytes == it->second.sizeBytes;
    }

    void remove(const std::string& path) { map.erase(path); }

    void pruneMissing(const std::unordered_set<std::string>& existingPaths)
    {
        for (auto it = map.begin(); it != map.end();) {
            if (existingPaths.find(it->first) == existingPaths.end())
                it = map.erase(it);
            else
                ++it;
        }
    }

    void pruneMissing()
    {
        for (auto it = map.begin(); it != map.end();) {
            if (!detail::statPath(it->first).exists)
                it = map.erase(it);
            else
                ++it;
        }
    }

    void clear() noexcept { map.clear(); }
    bool empty() const noexcept { return map.empty(); }
    size_t size() const noexcept { return map.size(); }

    const std::unordered_map<std::string, Entry>& entries() const noexcept { return map; }

private:
    std::unordered_map<std::string, Entry> map;
};

inline std::string serialize(const Manifest& manifest)
{
    std::vector<const Entry*> sorted;
    sorted.reserve(manifest.size());
    for (const auto& kv : manifest.entries())
        sorted.push_back(&kv.second);

    std::sort(sorted.begin(), sorted.end(), [](const Entry* a, const Entry* b) { return a->path < b->path; });

    std::string out;
    out += kManifestHeader;
    out.push_back('\n');
    for (const auto* entry : sorted) {
        out += std::to_string(entry->mtimeSeconds);
        out.push_back('\t');
        out += std::to_string(entry->sizeBytes);
        out.push_back('\t');
        out += detail::escapeField(entry->path);
        out.push_back('\n');
    }
    return out;
}

inline Manifest deserialize(const std::string& text)
{
    Manifest manifest;
    if (text.empty())
        return manifest;

    std::istringstream stream(text);
    std::string line;
    if (!std::getline(stream, line))
        return {};
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (line != kManifestHeader)
        return {};

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        const size_t firstTab = line.find('\t');
        if (firstTab == std::string::npos)
            return {};
        const size_t secondTab = line.find('\t', firstTab + 1);
        if (secondTab == std::string::npos)
            return {};
        if (line.find('\t', secondTab + 1) != std::string::npos)
            return {};

        int64_t mtimeSeconds = 0;
        uint64_t sizeBytes = 0;
        if (!detail::parseInt64(line.substr(0, firstTab), mtimeSeconds))
            return {};
        if (!detail::parseUint64(line.substr(firstTab + 1, secondTab - firstTab - 1), sizeBytes))
            return {};

        std::string unescapedPath;
        if (!detail::unescapeField(line.substr(secondTab + 1), unescapedPath) || unescapedPath.empty())
            return {};

        manifest.record(Entry { std::move(unescapedPath), mtimeSeconds, sizeBytes });
    }

    return manifest;
}

inline Manifest loadFromFile(const std::string& filePath)
{
    const auto st = detail::statPath(filePath);
    if (!st.exists || !st.isRegularFile || st.sizeBytes > kMaxManifestFileBytes)
        return {};

    std::ifstream in(filePath, std::ios::binary);
    if (!in.is_open())
        return {};

    std::string contents;
    contents.resize(static_cast<size_t>(st.sizeBytes));
    if (!contents.empty() && !in.read(contents.data(), static_cast<std::streamsize>(contents.size())))
        return {};

    return deserialize(contents);
}

inline bool saveToFileAtomic(const std::string& filePath, const Manifest& manifest)
{
    if (filePath.empty())
        return false;

    const std::filesystem::path target(filePath);
    std::error_code ec;
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
        if (ec)
            return false;
    }

    const auto tmpPath =
        std::filesystem::path(filePath + ".tmp." + detail::currentProcessIdString());
    const std::string data = serialize(manifest);

    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return false;
        if (!data.empty())
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmpPath, ec);
            return false;
        }
    }

#if defined(_WIN32)
    std::filesystem::remove(target, ec);
    ec.clear();
#endif
    std::filesystem::rename(tmpPath, target, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return false;
    }
    return true;
}

} // namespace roompluginmanifest
