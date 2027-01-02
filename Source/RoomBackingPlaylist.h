// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: local personal backing-track playlist model + JSON persistence.
// Zero JUCE dependencies — safe to compile and unit-test standalone.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace roombacking
{

enum class BackingPlaybackMode { StopAtEnd = 0, Continue = 1, RepeatOne = 2, RepeatPlaylist = 3 };

struct BackingPlaylistTrack
{
    std::string path;
};

// Personal, device-local backing playlist. All methods are intended to be called from
// the Message Thread (the processor timer polls it; the audio thread never touches it).
class BackingPlaylistModel
{
public:
    static constexpr double kDefaultVolume = 0.8;
    static constexpr int kFormatVersion = 1;

    const std::vector<BackingPlaylistTrack>& tracks() const noexcept { return tracks_; }
    int trackCount() const noexcept { return static_cast<int>(tracks_.size()); }

    const std::string& trackPath(int index) const noexcept
    {
        static const std::string empty;
        if (!isValidIndex(index))
            return empty;
        return tracks_[static_cast<std::size_t>(index)].path;
    }

    int selectedIndex() const noexcept { return selectedIndex_; }

    void setSelectedIndex(int index) noexcept
    {
        if (tracks_.empty()) {
            selectedIndex_ = -1;
            return;
        }
        selectedIndex_ = std::clamp(index, -1, trackCount() - 1);
    }

    BackingPlaybackMode playbackMode() const noexcept { return mode_; }
    void setPlaybackMode(BackingPlaybackMode mode) noexcept
    {
        if (mode == BackingPlaybackMode::StopAtEnd || mode == BackingPlaybackMode::Continue ||
            mode == BackingPlaybackMode::RepeatOne || mode == BackingPlaybackMode::RepeatPlaylist)
            mode_ = mode;
    }

    double volume() const noexcept { return volume_; }
    void setVolume(double v) noexcept { volume_ = std::clamp(v, 0.0, 1.0); }

    bool isMissing(int index) const noexcept
    {
        if (!isValidIndex(index))
            return true;
        return !fileExists(tracks_[static_cast<std::size_t>(index)].path);
    }

    static bool fileExists(const std::string& path) noexcept
    {
        if (path.empty())
            return false;
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec) && !ec;
    }

    // Appends a path. Returns the new index, or -1 for an empty path.
    int addTrack(const std::string& path)
    {
        if (path.empty())
            return -1;
        tracks_.push_back(BackingPlaylistTrack{path});
        const int idx = trackCount() - 1;
        if (selectedIndex_ < 0)
            selectedIndex_ = idx;
        return idx;
    }

    // Appends several paths. Returns the index of the first added track (or -1).
    int addTracks(const std::vector<std::string>& paths)
    {
        int firstAdded = -1;
        for (const auto& p : paths) {
            if (p.empty())
                continue;
            const int idx = addTrack(p);
            if (firstAdded < 0)
                firstAdded = idx;
        }
        return firstAdded;
    }

    bool removeTrack(int index)
    {
        if (!isValidIndex(index))
            return false;
        tracks_.erase(tracks_.begin() + index);
        if (tracks_.empty()) {
            selectedIndex_ = -1;
        } else if (selectedIndex_ == index) {
            selectedIndex_ = std::min(index, trackCount() - 1);
        } else if (selectedIndex_ > index) {
            --selectedIndex_;
        }
        return true;
    }

    // Moves the track at fromIndex so that it ends up at toIndex (final list position).
    bool moveTrack(int fromIndex, int toIndex)
    {
        const int n = trackCount();
        if (fromIndex < 0 || fromIndex >= n)
            return false;
        toIndex = std::clamp(toIndex, 0, n - 1);
        if (fromIndex == toIndex)
            return false;
        auto item = std::move(tracks_[static_cast<std::size_t>(fromIndex)]);
        tracks_.erase(tracks_.begin() + fromIndex);
        tracks_.insert(tracks_.begin() + toIndex, std::move(item));
        if (selectedIndex_ == fromIndex)
            selectedIndex_ = toIndex;
        else if (fromIndex < selectedIndex_ && selectedIndex_ <= toIndex)
            --selectedIndex_;
        else if (toIndex <= selectedIndex_ && selectedIndex_ < fromIndex)
            ++selectedIndex_;
        return true;
    }

    bool moveTrackUp(int index) { return index > 0 && moveTrack(index, index - 1); }
    bool moveTrackDown(int index) { return index >= 0 && index < trackCount() - 1 && moveTrack(index, index + 1); }

    void clear()
    {
        tracks_.clear();
        selectedIndex_ = -1;
    }

    int firstPlayableIndex() const noexcept
    {
        for (int i = 0; i < trackCount(); ++i)
            if (!isMissing(i))
                return i;
        return -1;
    }

    // Finds the next playable track after fromIndex, skipping missing files.
    // wrap = true wraps around to the beginning (RepeatPlaylist); otherwise stops at the end.
    int nextPlayableIndex(int fromIndex, bool wrap) const noexcept
    {
        const int n = trackCount();
        if (n <= 0)
            return -1;
        const int start = (fromIndex >= 0 && fromIndex < n) ? fromIndex + 1 : 0;
        for (int i = start; i < n; ++i)
            if (!isMissing(i))
                return i;
        if (wrap) {
            const int wrapEnd = std::clamp(start, 0, n);
            for (int i = 0; i < wrapEnd; ++i)
                if (!isMissing(i))
                    return i;
        }
        return -1;
    }

    // Auto-advance target for the given mode; -1 means stop (StopAtEnd, no playable next).
    int nextIndexForMode(int fromIndex, BackingPlaybackMode mode) const noexcept
    {
        if (trackCount() <= 0)
            return -1;
        switch (mode) {
        case BackingPlaybackMode::StopAtEnd:
            return -1;
        case BackingPlaybackMode::RepeatOne:
            return isValidIndex(fromIndex) && !isMissing(fromIndex) ? fromIndex : -1;
        case BackingPlaybackMode::Continue:
            return nextPlayableIndex(fromIndex, false);
        case BackingPlaybackMode::RepeatPlaylist:
            return nextPlayableIndex(fromIndex, true);
        }
        return -1;
    }

    int nextIndexAfterEos(int currentIndex) const noexcept { return nextIndexForMode(currentIndex, mode_); }

    void reset()
    {
        tracks_.clear();
        selectedIndex_ = -1;
        mode_ = BackingPlaybackMode::StopAtEnd;
        volume_ = kDefaultVolume;
    }

    static const char* modeToString(BackingPlaybackMode mode) noexcept
    {
        switch (mode) {
        case BackingPlaybackMode::StopAtEnd:
            return "stop_at_end";
        case BackingPlaybackMode::Continue:
            return "continue";
        case BackingPlaybackMode::RepeatOne:
            return "repeat_one";
        case BackingPlaybackMode::RepeatPlaylist:
            return "repeat_playlist";
        }
        return "stop_at_end";
    }

    static BackingPlaybackMode modeFromString(const std::string& text) noexcept
    {
        if (text == "continue")
            return BackingPlaybackMode::Continue;
        if (text == "repeat_one")
            return BackingPlaybackMode::RepeatOne;
        if (text == "repeat_playlist")
            return BackingPlaybackMode::RepeatPlaylist;
        return BackingPlaybackMode::StopAtEnd;
    }

    bool saveToFile(const std::string& filePath) const
    {
        std::ofstream out(std::filesystem::u8path(filePath), std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return false;
        std::ostringstream json;
        json << "{\n";
        json << "  \"version\": " << kFormatVersion << ",\n";
        json << "  \"selectedIndex\": " << selectedIndex_ << ",\n";
        json << "  \"playbackMode\": \"" << modeToString(mode_) << "\",\n";
        json << "  \"volume\": " << volume_ << ",\n";
        json << "  \"tracks\": [";
        for (std::size_t i = 0; i < tracks_.size(); ++i) {
            if (i != 0)
                json << ",";
            json << "\n    \"" << escapeJsonString(tracks_[i].path) << "\"";
        }
        if (!tracks_.empty())
            json << "\n  ";
        json << "]\n";
        json << "}\n";
        const std::string data = json.str();
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        return out.good();
    }

    bool loadFromFile(const std::string& filePath)
    {
        std::ifstream in(std::filesystem::u8path(filePath), std::ios::binary);
        if (!in.is_open())
            return false;
        std::ostringstream buffer;
        buffer << in.rdbuf();
        const std::string text = buffer.str();

        BackingPlaylistModel parsed;
        parsed.reset();
        parsed.tracks_.clear();
        parsed.selectedIndex_ = -1;

        JsonCursor cur{text};
        if (!parseRoot(cur, parsed))
            return false;

        parsed.selectedIndex_ =
            parsed.tracks_.empty() ? -1 : std::clamp(parsed.selectedIndex_, -1, parsed.trackCount() - 1);
        *this = std::move(parsed);
        return true;
    }

private:
    bool isValidIndex(int index) const noexcept { return index >= 0 && index < trackCount(); }

    static std::string escapeJsonString(const std::string& in)
    {
        std::string out;
        out.reserve(in.size() + 8);
        for (const unsigned char c : in) {
            switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[(c >> 4) & 0x0f];
                    out += hex[c & 0x0f];
                } else {
                    out += static_cast<char>(c);
                }
                break;
            }
        }
        return out;
    }

    struct JsonCursor
    {
        const std::string& s;
        std::size_t pos = 0;

        bool eof() const noexcept { return pos >= s.size(); }
        char peek() const noexcept { return pos < s.size() ? s[pos] : '\0'; }
        void skipWs() noexcept
        {
            while (!eof() && std::isspace(static_cast<unsigned char>(s[pos])))
                ++pos;
        }
        bool consume(char expected) noexcept
        {
            skipWs();
            if (peek() != expected)
                return false;
            ++pos;
            return true;
        }
        bool readString(std::string& out)
        {
            skipWs();
            if (peek() != '"')
                return false;
            ++pos;
            out.clear();
            while (!eof()) {
                const char c = s[pos++];
                if (c == '"')
                    return true;
                if (c == '\\') {
                    if (eof())
                        return false;
                    const char esc = s[pos++];
                    switch (esc) {
                    case '"':
                        out += '"';
                        break;
                    case '\\':
                        out += '\\';
                        break;
                    case '/':
                        out += '/';
                        break;
                    case 'b':
                        out += '\b';
                        break;
                    case 'f':
                        out += '\f';
                        break;
                    case 'n':
                        out += '\n';
                        break;
                    case 'r':
                        out += '\r';
                        break;
                    case 't':
                        out += '\t';
                        break;
                    case 'u': {
                        unsigned int code = 0;
                        for (int i = 0; i < 4; ++i) {
                            if (eof())
                                return false;
                            const char h = s[pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9')
                                code |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f')
                                code |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F')
                                code |= static_cast<unsigned int>(h - 'A' + 10);
                            else
                                return false;
                        }
                        appendUtf8(out, code);
                        break;
                    }
                    default:
                        return false;
                    }
                } else {
                    out += c;
                }
            }
            return false;
        }
        bool readNumber(double& out)
        {
            skipWs();
            const std::size_t start = pos;
            if (peek() == '-' || peek() == '+')
                ++pos;
            while (!eof() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '.' || peek() == 'e' ||
                              peek() == 'E' || peek() == '-' || peek() == '+'))
                ++pos;
            if (pos == start)
                return false;
            try {
                out = std::stod(s.substr(start, pos - start));
            } catch (...) {
                return false;
            }
            return true;
        }
        bool skipValue(int depth = 0)
        {
            if (depth > 16)
                return false;
            skipWs();
            if (eof())
                return false;
            const char c = peek();
            if (c == '"') {
                std::string ignored;
                return readString(ignored);
            }
            if (c == '{') {
                ++pos;
                skipWs();
                if (peek() == '}') {
                    ++pos;
                    return true;
                }
                for (;;) {
                    std::string key;
                    if (!readString(key))
                        return false;
                    if (!consume(':'))
                        return false;
                    if (!skipValue(depth + 1))
                        return false;
                    skipWs();
                    if (peek() == ',') {
                        ++pos;
                        continue;
                    }
                    if (peek() == '}') {
                        ++pos;
                        return true;
                    }
                    return false;
                }
            }
            if (c == '[') {
                ++pos;
                skipWs();
                if (peek() == ']') {
                    ++pos;
                    return true;
                }
                for (;;) {
                    if (!skipValue(depth + 1))
                        return false;
                    skipWs();
                    if (peek() == ',') {
                        ++pos;
                        continue;
                    }
                    if (peek() == ']') {
                        ++pos;
                        return true;
                    }
                    return false;
                }
            }
            if (c == 't' && s.compare(pos, 4, "true") == 0) {
                pos += 4;
                return true;
            }
            if (c == 'f' && s.compare(pos, 5, "false") == 0) {
                pos += 5;
                return true;
            }
            if (c == 'n' && s.compare(pos, 4, "null") == 0) {
                pos += 4;
                return true;
            }
            double number = 0.0;
            return readNumber(number);
        }

        static void appendUtf8(std::string& out, unsigned int code)
        {
            if (code <= 0x7f) {
                out += static_cast<char>(code);
            } else if (code <= 0x7ff) {
                out += static_cast<char>(0xc0 | (code >> 6));
                out += static_cast<char>(0x80 | (code & 0x3f));
            } else {
                out += static_cast<char>(0xe0 | (code >> 12));
                out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
                out += static_cast<char>(0x80 | (code & 0x3f));
            }
        }
    };

    static bool parseRoot(JsonCursor& cur, BackingPlaylistModel& out)
    {
        if (!cur.consume('{'))
            return false;
        cur.skipWs();
        if (cur.peek() == '}') {
            ++cur.pos;
            return true;
        }
        for (;;) {
            std::string key;
            if (!cur.readString(key))
                return false;
            if (!cur.consume(':'))
                return false;
            cur.skipWs();
            if (key == "version") {
                double v = 0.0;
                if (!cur.readNumber(v))
                    return false;
            } else if (key == "selectedIndex") {
                double v = -1.0;
                if (!cur.readNumber(v))
                    return false;
                out.selectedIndex_ = static_cast<int>(v);
            } else if (key == "volume") {
                double v = kDefaultVolume;
                if (!cur.readNumber(v))
                    return false;
                out.volume_ = std::clamp(v, 0.0, 1.0);
            } else if (key == "playbackMode") {
                std::string modeText;
                if (!cur.readString(modeText))
                    return false;
                out.mode_ = modeFromString(modeText);
            } else if (key == "tracks") {
                if (!cur.consume('['))
                    return false;
                cur.skipWs();
                if (cur.peek() == ']') {
                    ++cur.pos;
                } else {
                    for (;;) {
                        std::string path;
                        if (!cur.readString(path))
                            return false;
                        if (!path.empty())
                            out.tracks_.push_back(BackingPlaylistTrack{path});
                        cur.skipWs();
                        if (cur.peek() == ',') {
                            ++cur.pos;
                            continue;
                        }
                        if (cur.peek() == ']') {
                            ++cur.pos;
                            break;
                        }
                        return false;
                    }
                }
            } else {
                if (!cur.skipValue())
                    return false;
            }
            cur.skipWs();
            if (cur.peek() == ',') {
                ++cur.pos;
                continue;
            }
            if (cur.peek() == '}') {
                ++cur.pos;
                return true;
            }
            return false;
        }
    }

    std::vector<BackingPlaylistTrack> tracks_;
    int selectedIndex_ = -1;
    BackingPlaybackMode mode_ = BackingPlaybackMode::StopAtEnd;
    double volume_ = kDefaultVolume;
};

} // namespace roombacking
