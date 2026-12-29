// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cstddef>
#include <string>

namespace RoomTitle
{
inline constexpr int maxCharacters = 64;

// Sanitizes a UTF-8 room title: collapses ASCII control characters (\r, \n, \t)
// into single spaces, strips other ASCII control bytes, trims leading/trailing
// ASCII spaces, and caps length to maxCharacters UTF-8 codepoints.
inline std::string sanitizeUtf8(const std::string& raw)
{
    std::string cleaned;
    cleaned.reserve(raw.size());
    bool pendingSpace = false;
    int codepoints = 0;

    const auto appendCodepoint = [&](const char* bytes, size_t len) -> bool {
        if (codepoints >= maxCharacters)
            return false;
        cleaned.append(bytes, len);
        ++codepoints;
        return true;
    };

    for (size_t i = 0; i < raw.size(); ) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c < 0x80) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                if (!cleaned.empty())
                    pendingSpace = true;
            } else if (c >= 0x20 && c != 0x7f) {
                if (pendingSpace) {
                    if (codepoints + 2 > maxCharacters)
                        break;
                    const char sp = ' ';
                    if (!appendCodepoint(&sp, 1))
                        break;
                    pendingSpace = false;
                }
                const char ch = static_cast<char>(c);
                if (!appendCodepoint(&ch, 1))
                    break;
            }
            ++i;
            continue;
        }

        size_t seqLen = 1;
        if ((c & 0xE0) == 0xC0) seqLen = 2;
        else if ((c & 0xF0) == 0xE0) seqLen = 3;
        else if ((c & 0xF8) == 0xF0) seqLen = 4;
        if (i + seqLen > raw.size())
            seqLen = raw.size() - i;

        if (pendingSpace) {
            if (codepoints + 2 > maxCharacters)
                break;
            const char sp = ' ';
            if (!appendCodepoint(&sp, 1))
                break;
            pendingSpace = false;
        }
        if (!appendCodepoint(raw.data() + i, seqLen))
            break;
        i += seqLen;
    }

    return cleaned;
}

inline std::string displayTitle(const std::string& customTitle,
                                const std::string& roomCode,
                                const std::string& roomPrefix)
{
    const auto clean = sanitizeUtf8(customTitle);
    if (!clean.empty())
        return clean;
    if (roomCode.empty())
        return roomPrefix;
    return roomPrefix.empty() ? roomCode : (roomPrefix + " " + roomCode);
}
} // namespace RoomTitle
