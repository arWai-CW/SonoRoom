#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace roomlivemode
{
// Fixed-width masks mandated by the Live mode privacy spec.
inline constexpr const char* kMaskedServerAddress =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2.\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2."
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2.\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";
inline constexpr const char* kMaskedRoomCode =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";
inline constexpr const char* kMaskedPort =
    "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

inline std::string maskedServerAddress()
{
    return std::string(kMaskedServerAddress);
}

inline std::string maskedRoomCode()
{
    return std::string(kMaskedRoomCode);
}

inline bool isMaskedServerAddress(std::string_view value)
{
    return value == kMaskedServerAddress;
}

inline bool isMaskedRoomCode(std::string_view value)
{
    return value == kMaskedRoomCode;
}

// Non-empty values are replaced by a constant-width mask so the layout never
// leaks length information. Empty inputs stay empty so placeholders remain.
inline std::string maskServerAddress(std::string_view raw)
{
    return raw.empty() ? std::string() : maskedServerAddress();
}

inline std::string maskRoomCode(std::string_view raw)
{
    return raw.empty() ? std::string() : maskedRoomCode();
}

inline std::string formatServerForDisplay(std::string_view raw, bool liveModeEnabled)
{
    return liveModeEnabled ? maskServerAddress(raw) : std::string(raw);
}

inline std::string formatRoomCodeForDisplay(std::string_view raw, bool liveModeEnabled)
{
    return liveModeEnabled ? maskRoomCode(raw) : std::string(raw);
}

inline bool shouldAutoCopyInviteOnRoomCreated(bool liveModeEnabled) noexcept
{
    return !liveModeEnabled;
}

inline bool shouldClearHomeCodeOnRoomTransition(bool joined, bool wasInRoom) noexcept
{
    return joined != wasInRoom;
}

inline std::string formatPeerAddressForDisplay(bool liveModeEnabled, std::string_view ipaddr, int port)
{
    if (liveModeEnabled)
        return maskedServerAddress();
    std::string out(ipaddr);
    out += ':';
    out += std::to_string(port);
    return out;
}

// A tiny state helper shared by the hold-to-peek buttons. The real value is
// only ever surfaced while the button is physically held and Live mode is on.
struct PeekState
{
    bool held = false;

    void press() noexcept { held = true; }
    void release() noexcept { held = false; }

    bool shouldReveal(bool liveModeEnabled) const noexcept
    {
        return liveModeEnabled && held;
    }
};

namespace detail
{
inline bool isAsciiDigit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

inline bool isAsciiAlpha(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

inline bool isHexDigit(char c) noexcept
{
    return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool isHostChar(char c) noexcept
{
    return isAsciiAlpha(c) || isAsciiDigit(c) || c == '.' || c == '-' || c == '_' || c == '%';
}

inline bool isIpv4(std::string_view token)
{
    int parts = 0;
    size_t pos = 0;
    while (pos <= token.size())
    {
        const size_t dot = token.find('.', pos);
        const size_t end = dot == std::string_view::npos ? token.size() : dot;
        const size_t len = end - pos;
        if (len == 0 || len > 3)
            return false;
        int value = 0;
        for (size_t i = pos; i < end; ++i)
        {
            if (!isAsciiDigit(token[i]))
                return false;
            value = value * 10 + (token[i] - '0');
        }
        if (value > 255)
            return false;
        ++parts;
        if (dot == std::string_view::npos)
            break;
        pos = dot + 1;
    }
    return parts == 4;
}

inline bool looksLikeHostName(std::string_view token)
{
    if (token.empty())
        return false;
    size_t firstDot = token.find('.');
    if (firstDot == std::string_view::npos)
        return token == "localhost";
    size_t pos = 0;
    bool sawLetter = false;
    while (pos <= token.size())
    {
        const size_t dot = token.find('.', pos);
        const size_t end = dot == std::string_view::npos ? token.size() : dot;
        if (end == pos)
            return false;
        for (size_t i = pos; i < end; ++i)
        {
            const char c = token[i];
            if (!(isAsciiAlpha(c) || isAsciiDigit(c) || c == '-'))
                return false;
            if (isAsciiAlpha(c))
                sawLetter = true;
        }
        if (dot == std::string_view::npos)
            break;
        pos = dot + 1;
    }
    if (!sawLetter)
        return false;
    const auto lastDot = token.rfind('.');
    const auto tld = token.substr(lastDot + 1);
    if (tld.size() < 2)
        return false;
    for (const char c : tld)
        if (!isAsciiAlpha(c))
            return false;
    return true;
}

inline bool looksLikeIpv6(std::string_view token)
{
    int colons = 0;
    bool hasHex = false;
    for (const char c : token)
    {
        if (c == ':')
            ++colons;
        else if (isHexDigit(c))
            hasHex = true;
        else if (c != '.' && c != '%')
            return false;
    }
    return colons >= 2 && hasHex;
}

inline bool isPortToken(std::string_view token)
{
    if (token.empty() || token.size() > 5)
        return false;
    int value = 0;
    for (const char c : token)
    {
        if (!isAsciiDigit(c))
            return false;
        value = value * 10 + (c - '0');
    }
    return value > 0 && value <= 65535;
}

// Matches a single raw network endpoint starting at pos: host, host:port,
// IPv4[:port], [IPv6][:port], or bare IPv6. Returns the end offset.
inline bool matchAddressToken(std::string_view text, size_t pos, size_t& end)
{
    const size_t n = text.size();
    if (pos >= n)
        return false;
    if (pos > 0 && isHostChar(text[pos - 1]))
        return false;

    if (text[pos] == '[')
    {
        size_t close = pos + 1;
        while (close < n && text[close] != ']')
        {
            if (!(isHexDigit(text[close]) || text[close] == ':' || text[close] == '.'))
                return false;
            ++close;
        }
        if (close >= n || !looksLikeIpv6(text.substr(pos + 1, close - pos - 1)))
            return false;
        size_t candidateEnd = close + 1;
        if (candidateEnd < n && text[candidateEnd] == ':')
        {
            size_t portEnd = candidateEnd + 1;
            while (portEnd < n && isAsciiDigit(text[portEnd]))
                ++portEnd;
            if (!isPortToken(text.substr(candidateEnd + 1, portEnd - candidateEnd - 1)))
                return false;
            candidateEnd = portEnd;
        }
        end = candidateEnd;
        return true;
    }

    size_t j = pos;
    while (j < n && (isHostChar(text[j]) || text[j] == ':'))
        ++j;
    size_t trimmedEnd = j;
    while (trimmedEnd > pos && (text[trimmedEnd - 1] == '.' || text[trimmedEnd - 1] == '-'))
        --trimmedEnd;
    if (trimmedEnd == pos)
        return false;
    const auto token = text.substr(pos, trimmedEnd - pos);

    if (token.find(':') == std::string_view::npos)
    {
        if (isIpv4(token) || looksLikeHostName(token))
        {
            end = trimmedEnd;
            return true;
        }
        return false;
    }

    const size_t firstColon = token.find(':');
    const size_t lastColon = token.rfind(':');
    if (firstColon == lastColon)
    {
        const auto host = token.substr(0, firstColon);
        const auto port = token.substr(firstColon + 1);
        if (isPortToken(port) && (isIpv4(host) || looksLikeHostName(host)))
        {
            end = trimmedEnd;
            return true;
        }
        return false;
    }

    if (looksLikeIpv6(token))
    {
        end = trimmedEnd;
        return true;
    }
    return false;
}
} // namespace detail

// Masks raw hosts/IPs/ports embedded in status or error text. It also masks
// room:CODE@host[...] tokens and sonoroom://join/... invite links so a status
// banner cannot re-introduce a hidden code or endpoint.
inline std::string sanitizeText(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    const size_t n = text.size();
    size_t i = 0;
    while (i < n)
    {
        constexpr std::string_view joinPrefix = "sonoroom://join/";
        if (text.substr(i).rfind(joinPrefix, 0) == 0)
        {
            size_t j = i + joinPrefix.size();
            while (j < n)
            {
                const char c = text[j];
                const bool tokenChar = detail::isAsciiAlpha(c) || detail::isAsciiDigit(c) || c == '-' || c == '_'
                                       || c == '=' || c == '%' || c == '.';
                if (!tokenChar)
                    break;
                ++j;
            }
            out += maskedRoomCode();
            i = j;
            continue;
        }

        // Standalone "port 10999" phrases in server status/error text.
        if (i + 4 <= n && (i == 0 || !detail::isAsciiAlpha(text[i - 1]))
            && detail::isAsciiAlpha(text[i]) && detail::isAsciiAlpha(text[i + 1])
            && detail::isAsciiAlpha(text[i + 2]) && detail::isAsciiAlpha(text[i + 3]))
        {
            const auto word = text.substr(i, 4);
            const bool isPortWord = (word[0] == 'p' || word[0] == 'P') && (word[1] == 'o' || word[1] == 'O')
                && (word[2] == 'r' || word[2] == 'R') && (word[3] == 't' || word[3] == 'T');
            if (isPortWord)
            {
                size_t j = i + 4;
                while (j < n && text[j] == ' ')
                    ++j;
                size_t digitStart = j;
                while (j < n && detail::isAsciiDigit(text[j]))
                    ++j;
                if (j > digitStart && detail::isPortToken(text.substr(digitStart, j - digitStart)))
                {
                    out.append(text.substr(i, digitStart - i));
                    out += kMaskedPort;
                    i = j;
                    continue;
                }
            }
        }

        // Standalone ":port" not attached to a preceding host character.
        if (text[i] == ':' && i + 1 < n && detail::isAsciiDigit(text[i + 1])
            && (i == 0 || (!detail::isHostChar(text[i - 1]) && text[i - 1] != ':')))
        {
            size_t j = i + 1;
            while (j < n && detail::isAsciiDigit(text[j]))
                ++j;
            if (detail::isPortToken(text.substr(i + 1, j - i - 1)))
            {
                out += ':';
                out += kMaskedPort;
                i = j;
                continue;
            }
        }

        constexpr std::string_view roomPrefix = "room:";
        if (text.substr(i).rfind(roomPrefix, 0) == 0)
        {
            size_t codeEnd = i + roomPrefix.size();
            while (codeEnd < n && text[codeEnd] != '@' && text[codeEnd] != ' ' && text[codeEnd] != '\t'
                   && text[codeEnd] != '\n' && text[codeEnd] != '\r' && text[codeEnd] != ','
                   && text[codeEnd] != ')' && text[codeEnd] != ']')
                ++codeEnd;
            if (codeEnd > i + roomPrefix.size() && codeEnd < n && text[codeEnd] == '@')
            {
                out += roomPrefix;
                out += maskedRoomCode();
                out += '@';
                i = codeEnd + 1;
                continue;
            }
        }

        size_t tokenEnd = 0;
        if (detail::matchAddressToken(text, i, tokenEnd))
        {
            out += kMaskedServerAddress;
            i = tokenEnd;
            continue;
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

inline bool containsRawAddress(std::string_view text)
{
    for (size_t i = 0; i < text.size(); ++i)
    {
        size_t end = 0;
        if (detail::matchAddressToken(text, i, end))
            return true;
    }
    return false;
}
} // namespace roomlivemode
