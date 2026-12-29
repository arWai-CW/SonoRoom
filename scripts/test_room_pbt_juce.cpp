// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Deterministic Property-Based Tests for JUCE-dependent pure-logic headers:
//   - Source/RoomInvite.h
//   - Source/RoomServerAddress.h
//   - Source/RoomPendingPeers.h
//   - Source/ReleaseUpdate.h
//
// CMake wiring note: Source/RoomPendingPeers.h includes <JuceHeader.h> and uses
// unqualified juce::String / juce::Array, so CMakeLists.txt must register this
// target with juce_add_console_app + juce_generate_juce_header linking at least
// juce::juce_core (matching room_render_cache_test / room_undo_and_ghost_test).

#include "room_pbt.h"

#include "../Source/ReleaseUpdate.h"
#include "../Source/RoomInvite.h"
#include "../Source/RoomPendingPeers.h"
#include "../Source/RoomServerAddress.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{

constexpr size_t kMinIters = 300;

struct WrapperPair {
    juce::juce_wchar open;
    juce::juce_wchar close;
};

constexpr std::array<WrapperPair, 11> kWrappers{{
    {'"', '"'},
    {'\'', '\''},
    {'(', ')'},
    {'[', ']'},
    {'{', '}'},
    {'<', '>'},
    {U'\u201c', U'\u201d'},
    {U'\u2018', U'\u2019'},
    {U'\u300c', U'\u300d'},
    {U'\u300e', U'\u300f'},
    {U'\uff08', U'\uff09'},
}};

juce::String toJuceUtf8(const std::string& s)
{
    return juce::String::fromUTF8(s.data(), static_cast<int>(s.size()));
}

std::string toStdUtf8(const juce::String& s)
{
    const auto utf8 = s.toRawUTF8();
    return std::string(utf8, static_cast<size_t>(s.getNumBytesAsUTF8()));
}

bool isNormalizedInviteCode(const juce::String& code)
{
    if (code.isEmpty() || code.length() > 32)
        return false;
    if (code.startsWithChar('-') || code.endsWithChar('-'))
        return false;
    for (int i = 0; i < code.length(); ++i) {
        const auto ch = code[i];
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (!ok)
            return false;
    }
    return true;
}

juce::String genValidInviteCode(roompbt::Rng& rng)
{
    static constexpr char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-";
    static constexpr char kEdgeChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    constexpr size_t kNumChars = sizeof(kChars) - 1;
    constexpr size_t kNumEdge = sizeof(kEdgeChars) - 1;

    const size_t len = rng.genInt<size_t>(1, 32);
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        if (i == 0 || i + 1 == len)
            out.push_back(kEdgeChars[rng.nextU64() % kNumEdge]);
        else
            out.push_back(kChars[rng.nextU64() % kNumChars]);
    }
    return juce::String(out);
}

juce::String genValidHost(roompbt::Rng& rng)
{
    static constexpr char kLabels[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
    constexpr size_t kNumLabels = sizeof(kLabels) - 1;
    const size_t labelCount = rng.genInt<size_t>(1, 4);
    std::string host;
    for (size_t l = 0; l < labelCount; ++l) {
        if (l > 0)
            host.push_back('.');
        const size_t len = rng.genInt<size_t>(1, 10);
        for (size_t i = 0; i < len; ++i) {
            char c = kLabels[rng.nextU64() % kNumLabels];
            if ((i == 0 || i + 1 == len) && c == '-')
                c = 'a';
            host.push_back(c);
        }
    }
    return juce::String(host);
}

RoomServerAddress::Address genValidAddress(roompbt::Rng& rng, bool forceCustomPort = false)
{
    RoomServerAddress::Address addr;
    addr.host = genValidHost(rng);
    if (forceCustomPort) {
        int port = rng.genInt<int>(1, 65535);
        if (port == RoomServerAddress::defaultPort)
            port = 10999;
        addr.port = port;
    } else {
        const uint32_t bucket = rng.genInt<uint32_t>(0, 4);
        if (bucket == 0)
            addr.port = RoomServerAddress::defaultPort;
        else if (bucket == 1)
            addr.port = 1;
        else if (bucket == 2)
            addr.port = 65535;
        else
            addr.port = rng.genInt<int>(1, 65535);
    }
    return addr;
}

juce::String genSafeRoomToken(roompbt::Rng& rng, size_t minLen = 1, size_t maxLen = 14)
{
    static constexpr char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    constexpr size_t kCount = sizeof(kChars) - 1;
    const size_t len = rng.genInt<size_t>(minLen, maxLen);
    std::string s;
    s.reserve(len);
    for (size_t i = 0; i < len; ++i)
        s.push_back(kChars[rng.nextU64() % kCount]);
    return juce::String(s);
}

juce::String genValidHexDigest(roompbt::Rng& rng, bool mixCase = true)
{
    static constexpr char kLower[] = "0123456789abcdef";
    static constexpr char kUpper[] = "0123456789ABCDEF";
    std::string s;
    s.reserve(64);
    for (int i = 0; i < 64; ++i) {
        const size_t idx = static_cast<size_t>(rng.nextU64() % 16);
        s.push_back(mixCase && rng.genBool() ? kUpper[idx] : kLower[idx]);
    }
    return juce::String(s);
}

juce::String wrapWithPairs(const juce::String& inner, const std::vector<size_t>& pairIndices)
{
    juce::String prefix;
    juce::String suffix;
    for (const size_t idx : pairIndices) {
        const auto& w = kWrappers[idx];
        prefix += w.open;
        suffix = juce::String::charToString(w.close) + suffix;
    }
    return prefix + inner + suffix;
}

juce::String genNoiseWord(roompbt::Rng& rng)
{
    static const char* const kWords[] = {
        "Join",
        "room",
        "please",
        "now",
        "hello",
        "copy",
        "paste",
        "link:",
        "\xE9\x82\x80\xe8\xab\x8b", // 邀請
        "\xE9\x9F\xB3\xE6\xA8\x82", // 音樂
        "---",
        "***",
        "!!!",
        "alice@example.com",
        "foo=bar",
        "12345",
        "check",
        "this",
        "out!",
        "server",
        "port",
        "test",
        "ok",
    };
    constexpr size_t kCount = sizeof(kWords) / sizeof(kWords[0]);
    if (rng.chance(1, 5))
        return juce::String(rng.genAlnumString(1, 12));
    return toJuceUtf8(kWords[rng.nextU64() % kCount]);
}

bool isLowerHex64(const juce::String& s)
{
    if (s.length() != 64)
        return false;
    return s.containsOnly("0123456789abcdef");
}

// Strict split that preserves empty tokens (unlike juce::StringArray::fromTokens).
std::vector<juce::String> splitStrict(const juce::String& s, juce::juce_wchar delim)
{
    std::vector<juce::String> parts;
    int start = 0;
    for (int i = 0; i < s.length(); ++i) {
        if (s[i] == delim) {
            parts.push_back(s.substring(start, i));
            start = i + 1;
        }
    }
    parts.push_back(s.substring(start));
    return parts;
}

bool isStrictSemver(const juce::String& v)
{
    const auto parts = splitStrict(v, '.');
    if (parts.size() != 3)
        return false;
    for (const auto& p : parts) {
        if (p.isEmpty() || !p.containsOnly("0123456789"))
            return false;
    }
    return true;
}

std::string genAdversarialJuceUtf8(roompbt::Rng& rng, size_t maxTokens = 40)
{
    static const char* const kExtra[] = {
        "sonoroom://join/",
        "sonoroom://join?",
        "sonoroom://other/",
        "sonobus://",
        "https://go.sonobus.net/sblaunch?g=",
        "http://go.sonobus.net/sblaunch?",
        "https://example.org/",
        "room:",
        "@",
        ":10998",
        ":0",
        ":65536",
        ":99999999",
        "../",
        "..\\",
        "/etc/passwd",
        "C:\\Windows\\",
        "a:b",
        ".. ",
        "foo.",
        "\xE2\x80\x9C",
        "\xE2\x80\x9D",
        "\xE3\x80\x8C",
        "\xE3\x80\x8D",
        "\xE3\x80\x8E",
        "\xE3\x80\x8F",
        "\xEF\xBC\x88",
        "\xEF\xBC\x89",
    };
    constexpr size_t kNumExtra = sizeof(kExtra) / sizeof(kExtra[0]);
    if (rng.chance(1, 3))
        return rng.genAdversarialString(maxTokens);
    const size_t n = rng.genInt<size_t>(0, maxTokens);
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        if (rng.genBool())
            out += kExtra[rng.nextU64() % kNumExtra];
        else
            out += rng.genAdversarialString(3);
    }
    return out;
}

//==============================================================================
// Group 1: RoomInvite.h

bool propInvitePairedWrapperRoundTrip(roompbt::Rng& rng, size_t, std::string& detail)
{
    const auto code = genValidInviteCode(rng);
    const bool withServer = rng.genBool();
    const auto server = withServer ? genValidAddress(rng) : RoomServerAddress::Address{};
    const auto kind = rng.genInt<int>(0, 3);

    juce::String target;
    bool isShort = false;
    if (kind == 0) {
        target = RoomInvite::link(code, server);
        isShort = true;
    } else if (kind == 1) {
        const auto room = genSafeRoomToken(rng, 1, 12);
        const auto pass = rng.genBool() ? genSafeRoomToken(rng, 1, 10) : juce::String();
        target = RoomInvite::parameterLink(room, pass, rng.genBool(), server);
    } else if (kind == 2) {
        const auto room = genSafeRoomToken(rng, 1, 12);
        target = "https://go.sonobus.net/sblaunch?s=" + genValidHost(rng) + "&g=" + room;
    } else {
        const auto room = genSafeRoomToken(rng, 1, 12);
        target = "sonobus://" + genValidHost(rng) + ":10999/?g=" + room;
    }

    const size_t depth = rng.genInt<size_t>(1, 4);
    std::vector<size_t> layers;
    layers.reserve(depth);
    for (size_t i = 0; i < depth; ++i)
        layers.push_back(rng.genInt<size_t>(0, kWrappers.size() - 1));

    const auto wrapped = wrapWithPairs(target, layers);
    const auto extracted = RoomInvite::extractLink(wrapped);
    if (extracted != target) {
        detail = "wrapped=" + roompbt::escapeForLog(toStdUtf8(wrapped)) +
                 " expected=" + roompbt::escapeForLog(toStdUtf8(target)) +
                 " got=" + roompbt::escapeForLog(toStdUtf8(extracted));
        return false;
    }

    if (isShort) {
        const auto parsed = RoomInvite::parseShortInvite(extracted);
        if (parsed.code != code.toUpperCase() || parsed.server.host != server.host ||
            (withServer && parsed.server.port != server.port) || (!withServer && static_cast<bool>(parsed.server))) {
            detail = "extracted=" + roompbt::escapeForLog(toStdUtf8(extracted)) +
                     " expectedCode=" + roompbt::escapeForLog(toStdUtf8(code.toUpperCase())) +
                     " gotCode=" + roompbt::escapeForLog(toStdUtf8(parsed.code)) +
                     " expectedServer=" + roompbt::escapeForLog(toStdUtf8(server.toString())) +
                     " gotServer=" + roompbt::escapeForLog(toStdUtf8(parsed.server.toString()));
            return false;
        }
    }
    return true;
}

bool propInviteClipboardNoiseExtraction(roompbt::Rng& rng, size_t, std::string& detail)
{
    static const char* const kSeps[] = {" ", "  ", "\t", "\n", "\r\n"};
    constexpr size_t kNumSeps = sizeof(kSeps) / sizeof(kSeps[0]);

    // First half: valid invite links embedded in random surrounding text.
    const auto code = genValidInviteCode(rng);
    const auto server = rng.genBool() ? genValidAddress(rng) : RoomServerAddress::Address{};
    const int kind = rng.genInt<int>(0, 2);
    juce::String target;
    bool isSonoRoom = false;
    if (kind == 0) {
        target = RoomInvite::link(code, server);
        isSonoRoom = true;
    } else if (kind == 1) {
        target = RoomInvite::parameterLink(
            genSafeRoomToken(rng), rng.genBool() ? genSafeRoomToken(rng) : juce::String(), rng.genBool(), server);
        isSonoRoom = true;
    } else {
        target = "https://go.sonobus.net/sblaunch?s=" + genValidHost(rng) + "&g=" + genSafeRoomToken(rng);
    }

    const size_t beforeCount = rng.genInt<size_t>(0, 5);
    const size_t afterCount = rng.genInt<size_t>(0, 5);
    juce::String text;
    for (size_t i = 0; i < beforeCount; ++i)
        text += genNoiseWord(rng) + kSeps[rng.nextU64() % kNumSeps];

    const size_t wrapDepth = rng.genInt<size_t>(0, 2);
    std::vector<size_t> layers;
    for (size_t i = 0; i < wrapDepth; ++i)
        layers.push_back(rng.genInt<size_t>(0, kWrappers.size() - 1));
    text += wrapWithPairs(target, layers);

    for (size_t i = 0; i < afterCount; ++i)
        text += kSeps[rng.nextU64() % kNumSeps] + genNoiseWord(rng);

    const auto extracted = RoomInvite::extractLink(text);
    if (extracted != target) {
        detail = "extract mismatch: text=" + roompbt::escapeForLog(toStdUtf8(text)) +
                 " expected=" + roompbt::escapeForLog(toStdUtf8(target)) +
                 " got=" + roompbt::escapeForLog(toStdUtf8(extracted));
        return false;
    }

    const auto implicitClip = RoomInvite::clipboardInvite(text, false);
    const auto explicitClip = RoomInvite::clipboardInvite(text, true);
    if (isSonoRoom && implicitClip != target) {
        detail =
            "implicit clipboardInvite rejected sonoroom link: got=" + roompbt::escapeForLog(toStdUtf8(implicitClip));
        return false;
    }
    if (!isSonoRoom && implicitClip.isNotEmpty()) {
        detail = "implicit clipboardInvite accepted non-sonoroom link: got=" +
                 roompbt::escapeForLog(toStdUtf8(implicitClip));
        return false;
    }
    if (explicitClip != target) {
        detail = "explicit clipboardInvite mismatch: expected=" + roompbt::escapeForLog(toStdUtf8(target)) +
                 " got=" + roompbt::escapeForLog(toStdUtf8(explicitClip));
        return false;
    }

    // Second half: non-SonoRoom URLs must be rejected.
    static const char* const kBadUrls[] = {
        "https://example.org/sblaunch?g=Room",
        "http://evil.example/sblaunch?s=a&g=Room",
        "https://go.sonobus.net/sblaunch?g=",
        "https://go.sonobus.net/other?g=Room",
        "https://go.sonobus.net/sblaunch.evil.example?g=Room",
        "sonoroom://elsewhere/AB234",
        "sonoroom://join/",
        "mailto:alice@example.com",
        "ftp://example.org/file?g=Room",
    };
    const juce::String badUrl = kBadUrls[rng.nextU64() % (sizeof(kBadUrls) / sizeof(kBadUrls[0]))];
    const auto badText = genNoiseWord(rng) + " " + badUrl + " " + genNoiseWord(rng);
    if (RoomInvite::extractLink(badText).isNotEmpty() || RoomInvite::isParameterLink(juce::URL(badUrl))) {
        detail = "non-SonoRoom URL accepted: " + roompbt::escapeForLog(toStdUtf8(badUrl));
        return false;
    }
    return true;
}

bool propInviteShortCodeRoundTrip(roompbt::Rng& rng, size_t, std::string& detail)
{
    const auto code = genValidInviteCode(rng);
    const bool withServer = rng.genBool();
    const auto server = withServer ? genValidAddress(rng) : RoomServerAddress::Address{};

    const auto shared = RoomInvite::shareableCode(code, server);
    const auto parsedShared = RoomInvite::parseShortInvite(shared);
    if (parsedShared.code != code.toUpperCase() || parsedShared.server.host != server.host ||
        (withServer && parsedShared.server.port != server.port) ||
        (!withServer && static_cast<bool>(parsedShared.server))) {
        detail = "shareableCode round-trip failed: input=" + roompbt::escapeForLog(toStdUtf8(shared)) +
                 " code=" + roompbt::escapeForLog(toStdUtf8(code)) +
                 " gotCode=" + roompbt::escapeForLog(toStdUtf8(parsedShared.code)) +
                 " server=" + roompbt::escapeForLog(toStdUtf8(server.toString())) +
                 " gotServer=" + roompbt::escapeForLog(toStdUtf8(parsedShared.server.toString()));
        return false;
    }

    const auto fullLink = RoomInvite::link(code, server);
    const auto parsedLink = RoomInvite::parseShortInvite(fullLink);
    if (parsedLink.code != code.toUpperCase() || parsedLink.server.host != server.host ||
        (withServer && parsedLink.server.port != server.port) ||
        (!withServer && static_cast<bool>(parsedLink.server))) {
        detail = "link round-trip failed: input=" + roompbt::escapeForLog(toStdUtf8(fullLink));
        return false;
    }

    if (withServer) {
        if (RoomInvite::clipboardInvite(shared, false).isNotEmpty()) {
            detail = "shareableCode bypassed explicitPaste guard: " + roompbt::escapeForLog(toStdUtf8(shared));
            return false;
        }
        if (RoomInvite::clipboardInvite(shared, true) != shared) {
            detail = "explicit paste rejected valid shareableCode: " + roompbt::escapeForLog(toStdUtf8(shared));
            return false;
        }
    }

    // Malformed short invites must be rejected.
    static const char* const kMalformed[] = {
        "room:AB234@",
        "room:@your-server.example",
        "room:AB234@your-server.example:0",
        "room:AB234@your-server.example:65536",
        "room:AB234@your-server.example@other.example",
        "room:AB234@your-server.example/path",
        "room:AB234@your-server.example?g=Other",
        "room:AB234@your-server.example extra",
        "sonoroom://join/AB234?server=example.org",
        "sonoroom://join/-AB234",
        "sonoroom://join/AB234-",
        "alice@example.com",
    };
    const auto bad = kMalformed[rng.nextU64() % (sizeof(kMalformed) / sizeof(kMalformed[0]))];
    const auto parsedBad = RoomInvite::parseShortInvite(bad);
    if (parsedBad.code.isNotEmpty() || static_cast<bool>(parsedBad.server)) {
        detail = "malformed short invite accepted: " + roompbt::escapeForLog(bad);
        return false;
    }
    return true;
}

bool propInviteAdversarialNoCrash(roompbt::Rng& rng, size_t iter, std::string& detail)
{
    std::string raw = genAdversarialJuceUtf8(rng, iter % 50 == 0 ? 120 : 32);
    if (iter == 0)
        raw = std::string(1024, 'A');
    else if (iter == 1)
        raw = "sonoroom://join/" + std::string(512, 'X');
    const juce::String input = toJuceUtf8(raw);

    try {
        const auto code = RoomInvite::parseCode(input);
        if (code.isNotEmpty() && !isNormalizedInviteCode(code)) {
            detail = "parseCode produced invalid code=" + roompbt::escapeForLog(toStdUtf8(code)) +
                     " from input=" + roompbt::escapeForLog(raw);
            return false;
        }

        const auto invite = RoomInvite::parseShortInvite(input);
        if (invite.code.isNotEmpty() && !isNormalizedInviteCode(invite.code)) {
            detail = "parseShortInvite produced invalid code=" + roompbt::escapeForLog(toStdUtf8(invite.code)) +
                     " from input=" + roompbt::escapeForLog(raw);
            return false;
        }
        if (invite.server && (invite.server.port <= 0 || invite.server.port > 65535)) {
            detail = "parseShortInvite produced out-of-range port=" + std::to_string(invite.server.port);
            return false;
        }

        const auto extracted = RoomInvite::extractLink(input);
        if (extracted.length() > input.length()) {
            detail = "extractLink grew beyond input length: " + std::to_string(extracted.length()) + " > " +
                     std::to_string(input.length());
            return false;
        }

        const auto clipImplicit = RoomInvite::clipboardInvite(input, false);
        const auto clipExplicit = RoomInvite::clipboardInvite(input, true);
        if (clipImplicit.length() > input.length() || clipExplicit.length() > input.length()) {
            detail = "clipboardInvite grew beyond input length";
            return false;
        }
    } catch (const std::exception& e) {
        detail = std::string("unexpected exception: ") + e.what() + " input=" + roompbt::escapeForLog(raw);
        return false;
    } catch (...) {
        detail = "unexpected unknown exception input=" + roompbt::escapeForLog(raw);
        return false;
    }
    return true;
}

//==============================================================================
// Group 2: RoomServerAddress.h

bool propServerAddressHostPortRoundTrip(roompbt::Rng& rng, size_t, std::string& detail)
{
    const auto addr = genValidAddress(rng);
    const juce::String padL = rng.genBool() ? "  " : "";
    const juce::String padR = rng.genBool() ? "\t" : "";

    if (addr.port == RoomServerAddress::defaultPort && rng.genBool()) {
        // Bare host defaults to defaultPort.
        const auto parsed = RoomServerAddress::parse(padL + addr.host + padR);
        if (!parsed || parsed.host != addr.host || parsed.port != RoomServerAddress::defaultPort ||
            parsed.toString() != addr.host) {
            detail = "bare host round-trip failed: host=" + roompbt::escapeForLog(toStdUtf8(addr.host)) +
                     " got=" + roompbt::escapeForLog(toStdUtf8(parsed.toString())) +
                     " port=" + std::to_string(parsed.port);
            return false;
        }
    } else {
        const auto input = padL + addr.host + ":" + juce::String(addr.port) + padR;
        const auto parsed = RoomServerAddress::parse(input);
        if (!parsed || parsed.host != addr.host || parsed.port != addr.port) {
            detail = "host:port parse failed: input=" + roompbt::escapeForLog(toStdUtf8(input)) +
                     " got=" + roompbt::escapeForLog(toStdUtf8(parsed.toString())) +
                     " port=" + std::to_string(parsed.port);
            return false;
        }
        const auto canonical = parsed.toString();
        const bool expectOmittedPort = (addr.port == RoomServerAddress::defaultPort);
        if (expectOmittedPort && canonical != addr.host) {
            detail = "default port not canonicalized out: " + roompbt::escapeForLog(toStdUtf8(canonical));
            return false;
        }
        if (!expectOmittedPort && canonical != addr.host + ":" + juce::String(addr.port)) {
            detail = "custom port canonical form mismatch: " + roompbt::escapeForLog(toStdUtf8(canonical));
            return false;
        }
        const auto reparsed = RoomServerAddress::parse(canonical);
        if (!reparsed || reparsed.host != parsed.host || reparsed.port != parsed.port) {
            detail = "canonical form failed re-parse: " + roompbt::escapeForLog(toStdUtf8(canonical));
            return false;
        }
    }
    return true;
}

bool propServerAddressIpv6RoundTrip(roompbt::Rng& rng, size_t, std::string& detail)
{
    static const char* const kIpv6Hosts[] = {
        "::1", "2001:db8::1", "fe80::1", "2001:db8:85a3::8a2e:370:7334", "::ffff:192.0.2.1",
    };
    const juce::String ipv6 = kIpv6Hosts[rng.nextU64() % (sizeof(kIpv6Hosts) / sizeof(kIpv6Hosts[0]))];
    const int port = rng.genBool() ? RoomServerAddress::defaultPort : rng.genInt<int>(1, 65535);
    const juce::String input = "[" + ipv6 + "]:" + juce::String(port);

    const auto parsed = RoomServerAddress::parse(input);
    if (!parsed || parsed.port != port) {
        detail = "IPv6 address rejected or wrong port: input=" + roompbt::escapeForLog(toStdUtf8(input)) +
                 " parsedHost=" + roompbt::escapeForLog(toStdUtf8(parsed.host)) +
                 " parsedPort=" + std::to_string(parsed.port);
        return false;
    }
    const auto reparsed = RoomServerAddress::parse(parsed.toString());
    if (!reparsed || reparsed.host != parsed.host || reparsed.port != parsed.port) {
        detail = "IPv6 toString failed round-trip: input=" + roompbt::escapeForLog(toStdUtf8(input)) +
                 " toString=" + roompbt::escapeForLog(toStdUtf8(parsed.toString()));
        return false;
    }
    return true;
}

bool propServerAddressAdversarial(roompbt::Rng& rng, size_t, std::string& detail)
{
    static const char* const kInvalid[] = {
        "",
        "   ",
        ":10998",
        " :10998",
        "host:",
        "host:0",
        "host:65536",
        "host:99999",
        "host:9999999999999999",
        "host:-1",
        "host:+123",
        "host:12x",
        "https://host",
        "host:1:2",
        "host name:10998",
        "host/path",
        "host?a=b",
    };
    const auto bad = kInvalid[rng.nextU64() % (sizeof(kInvalid) / sizeof(kInvalid[0]))];
    if (static_cast<bool>(RoomServerAddress::parse(bad))) {
        detail = "invalid server address accepted: " + roompbt::escapeForLog(bad);
        return false;
    }

    const std::string raw = genAdversarialJuceUtf8(rng, 24);
    try {
        const auto parsed = RoomServerAddress::parse(toJuceUtf8(raw));
        if (parsed) {
            if (parsed.host.isEmpty()) {
                detail = "truthy Address has empty host for input=" + roompbt::escapeForLog(raw);
                return false;
            }
            if (parsed.port <= 0 || parsed.port > 65535) {
                detail = "port out of range: " + std::to_string(parsed.port) + " input=" + roompbt::escapeForLog(raw);
                return false;
            }
            const auto reparsed = RoomServerAddress::parse(parsed.toString());
            if (!reparsed || reparsed.host != parsed.host || reparsed.port != parsed.port) {
                detail = "parsed Address failed canonical round-trip: input=" + roompbt::escapeForLog(raw) +
                         " toString=" + roompbt::escapeForLog(toStdUtf8(parsed.toString()));
                return false;
            }
        }
    } catch (const std::exception& e) {
        detail = std::string("unexpected exception: ") + e.what() + " input=" + roompbt::escapeForLog(raw);
        return false;
    } catch (...) {
        detail = "unexpected unknown exception input=" + roompbt::escapeForLog(raw);
        return false;
    }
    return true;
}

//==============================================================================
// Group 3: RoomPendingPeers.h (Stateful Model-Based PBT)

enum class PeerOpKind { pending, failed, blocked, left, reset };

struct PeerOp {
    PeerOpKind kind = PeerOpKind::pending;
    size_t groupIdx = 0;
    size_t userIdx = 0;
    int port = 0;
};

const char* peerOpName(PeerOpKind k)
{
    switch (k) {
    case PeerOpKind::pending:
        return "pending";
    case PeerOpKind::failed:
        return "failed";
    case PeerOpKind::blocked:
        return "blocked";
    case PeerOpKind::left:
        return "left";
    case PeerOpKind::reset:
        return "reset";
    }
    return "?";
}

std::string formatPeerOps(const std::vector<PeerOp>& ops, const std::vector<juce::String>& groups,
                          const std::vector<juce::String>& users)
{
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < ops.size(); ++i) {
        if (i > 0)
            oss << ", ";
        const auto& op = ops[i];
        oss << peerOpName(op.kind);
        if (op.kind != PeerOpKind::reset)
            oss << "(" << toStdUtf8(groups[op.groupIdx]) << "," << toStdUtf8(users[op.userIdx]) << ")";
    }
    oss << "]";
    return oss.str();
}

bool checkPendingPeersSequence(const std::vector<PeerOp>& ops, const std::vector<juce::String>& groups,
                               const std::vector<juce::String>& users, std::string* why = nullptr)
{
    using State = RoomPendingPeers::PendingPeerStatus::State;
    using Key = std::pair<juce::String, juce::String>;
    RoomPendingPeers dut;
    std::map<Key, State> model;

    for (size_t step = 0; step < ops.size(); ++step) {
        const auto& op = ops[step];
        const auto& group = groups[op.groupIdx];
        const auto& user = users[op.userIdx];
        const Key key{group, user};

        switch (op.kind) {
        case PeerOpKind::pending:
            dut.peerPendingJoin(group, user);
            model[key] = State::connecting;
            break;
        case PeerOpKind::failed:
            dut.peerFailedJoin(group, user);
            if (auto it = model.find(key); it != model.end() && it->second != State::blocked)
                it->second = State::failed;
            break;
        case PeerOpKind::blocked:
            dut.peerBlockedJoin(group, user, "192.0.2.1", op.port);
            if (auto it = model.find(key); it != model.end())
                it->second = State::blocked;
            break;
        case PeerOpKind::left:
            dut.peerLeftGroup(group, user);
            model.erase(key);
            break;
        case PeerOpKind::reset:
            dut.reset();
            model.clear();
            break;
        }

        if (dut.getPendingPeerCount() != static_cast<int>(model.size())) {
            if (why != nullptr) {
                *why = "step=" + std::to_string(step) +
                       " count mismatch: dut=" + std::to_string(dut.getPendingPeerCount()) +
                       " model=" + std::to_string(model.size());
            }
            return false;
        }

        for (const auto& g : groups) {
            std::map<juce::String, State> expectedInGroup;
            for (const auto& kv : model) {
                if (kv.first.first == g)
                    expectedInGroup[kv.first.second] = kv.second;
            }
            const auto actual = dut.getPendingPeers(g);
            std::map<juce::String, State> actualInGroup;
            for (const auto& item : actual)
                actualInGroup[item.name] = item.state;

            if (actualInGroup != expectedInGroup) {
                if (why != nullptr) {
                    *why = "step=" + std::to_string(step) + " group=" + toStdUtf8(g) +
                           " peers mismatch: dutCount=" + std::to_string(actualInGroup.size()) +
                           " modelCount=" + std::to_string(expectedInGroup.size());
                }
                return false;
            }
        }
    }
    return true;
}

bool propPendingPeersSingleGroupModel(roompbt::Rng& rng, size_t, std::string& detail)
{
    const std::vector<juce::String> groups{"roomA"};
    const std::vector<juce::String> users{"alice", "bob", "carol", "dave", "eve"};
    const size_t nOps = rng.genInt<size_t>(1, 64);
    std::vector<PeerOp> ops;
    ops.reserve(nOps);
    for (size_t i = 0; i < nOps; ++i) {
        const uint32_t roll = rng.genInt<uint32_t>(0, 19);
        PeerOp op;
        if (roll < 7)
            op.kind = PeerOpKind::pending;
        else if (roll < 11)
            op.kind = PeerOpKind::failed;
        else if (roll < 14)
            op.kind = PeerOpKind::blocked;
        else if (roll < 18)
            op.kind = PeerOpKind::left;
        else
            op.kind = PeerOpKind::reset;
        op.groupIdx = 0;
        op.userIdx = rng.genInt<size_t>(0, users.size() - 1);
        op.port = rng.genInt<int>(1024, 65535);
        ops.push_back(op);
    }

    std::string why;
    if (!checkPendingPeersSequence(ops, groups, users, &why)) {
        const auto shrunk = roompbt::shrinkVector(ops, [&](const std::vector<PeerOp>& cand) {
            return !checkPendingPeersSequence(cand, groups, users, nullptr);
        });
        checkPendingPeersSequence(shrunk, groups, users, &why);
        detail = why + " shrunk=" + formatPeerOps(shrunk, groups, users);
        return false;
    }
    return true;
}

bool propPendingPeersMultiGroupModel(roompbt::Rng& rng, size_t, std::string& detail)
{
    const std::vector<juce::String> groups{"roomA", "roomB", "roomC"};
    const std::vector<juce::String> users{"alice", "bob", "carol"};
    const size_t nOps = rng.genInt<size_t>(1, 48);
    std::vector<PeerOp> ops;
    ops.reserve(nOps);
    for (size_t i = 0; i < nOps; ++i) {
        const uint32_t roll = rng.genInt<uint32_t>(0, 19);
        PeerOp op;
        if (roll < 7)
            op.kind = PeerOpKind::pending;
        else if (roll < 11)
            op.kind = PeerOpKind::failed;
        else if (roll < 14)
            op.kind = PeerOpKind::blocked;
        else if (roll < 18)
            op.kind = PeerOpKind::left;
        else
            op.kind = PeerOpKind::reset;
        op.groupIdx = rng.genInt<size_t>(0, groups.size() - 1);
        op.userIdx = rng.genInt<size_t>(0, users.size() - 1);
        op.port = rng.genInt<int>(1024, 65535);
        ops.push_back(op);
    }

    std::string why;
    if (!checkPendingPeersSequence(ops, groups, users, &why)) {
        const auto shrunk = roompbt::shrinkVector(ops, [&](const std::vector<PeerOp>& cand) {
            return !checkPendingPeersSequence(cand, groups, users, nullptr);
        });
        checkPendingPeersSequence(shrunk, groups, users, &why);
        detail = why + " shrunk=" + formatPeerOps(shrunk, groups, users);
        return false;
    }
    return true;
}

//==============================================================================
// Group 4: ReleaseUpdate.h

bool propReleaseUpdateZipEntrySecurity(roompbt::Rng& rng, size_t, std::string& detail)
{
    using namespace ReleaseUpdate;

    // Unsafe paths must ALWAYS be rejected regardless of file type / symlink flag.
    static const char* const kUnsafePaths[] = {
        "",
        "../evil",
        "..\\evil",
        "SonoRoom.app/../../evil",
        "SonoRoom.app\\..\\..\\evil",
        "/etc/passwd",
        "\\Windows\\System32\\evil.dll",
        "C:\\Windows\\evil.exe",
        "C:/Windows/evil.exe",
        "file.txt:stream",
        ".",
        "..",
        "...",
        "dir/..",
        "dir/.. ",
        "dir/. ",
        "dir/foo./bar",
        "dir/foo /bar",
        "dir/trailing.",
        "dir/trailing ",
    };
    const uint32_t anyType = rng.genInt<uint32_t>(0, 15);
    const uint32_t modeLow = rng.genInt<uint32_t>(0, 0x0fffffffu);
    const uint32_t attrs = (anyType << 28) | modeLow;
    const bool symFlag = rng.genBool();

    const juce::String unsafePath = kUnsafePaths[rng.nextU64() % (sizeof(kUnsafePaths) / sizeof(kUnsafePaths[0]))];
    if (isSafeRelativeZipEntryPath(unsafePath) || isSafeZipEntry(unsafePath, symFlag, attrs)) {
        detail = "unsafe zip path accepted: path=" + roompbt::escapeForLog(toStdUtf8(unsafePath)) +
                 " sym=" + (symFlag ? "1" : "0") + " attrs=0x" + [&] {
                     std::ostringstream oss;
                     oss << std::hex << attrs;
                     return oss.str();
                 }();
        return false;
    }

    // Build a random safe relative path.
    const size_t depth = rng.genInt<size_t>(1, 4);
    juce::String safePath;
    for (size_t i = 0; i < depth; ++i) {
        if (i > 0)
            safePath += rng.genBool() ? "/" : "\\";
        safePath += genSafeRoomToken(rng, 1, 10);
    }
    if (rng.chance(1, 5))
        safePath += "/";

    // Symlinks (flag or S_IFLNK) and all special Unix types MUST be rejected.
    const bool allowedType = (anyType == 0x0u || anyType == 0x4u || anyType == 0x8u);
    const bool expectedSafe = (!symFlag && allowedType);
    const bool actualSafe = isSafeZipEntry(safePath, symFlag, attrs);

    juce::ZipFile::ZipEntry entry{};
    entry.filename = safePath;
    entry.isSymbolicLink = symFlag;
    entry.externalFileAttributes = attrs;
    const bool actualEntrySafe = isSafeZipEntry(&entry);

    if (actualSafe != expectedSafe || actualEntrySafe != expectedSafe) {
        std::ostringstream oss;
        oss << "zip entry verdict mismatch: path=" << roompbt::escapeForLog(toStdUtf8(safePath)) << " sym=" << symFlag
            << " unixType=0x" << std::hex << anyType << " expected=" << expectedSafe << " actual=" << actualSafe
            << " entryActual=" << actualEntrySafe;
        detail = oss.str();
        return false;
    }
    if (isSafeZipEntry(nullptr)) {
        detail = "null ZipEntry accepted";
        return false;
    }
    return true;
}

bool propReleaseUpdateTagAndDigest(roompbt::Rng& rng, size_t iter, std::string& detail)
{
    using namespace ReleaseUpdate;

    // 1) Valid semver tag round-trip.
    const int maj = rng.genInt<int>(0, 99);
    const int min = rng.genInt<int>(0, 99);
    const int pat = rng.genInt<int>(0, 99);
    const juce::String validVersion = juce::String(maj) + "." + juce::String(min) + "." + juce::String(pat);
    if (versionFromTag("v" + validVersion) != validVersion) {
        detail = "valid tag rejected: v" + toStdUtf8(validVersion);
        return false;
    }

    // 2) Adversarial tag parsing: accepted output MUST be strict semver matching tag == "v" + version.
    std::string rawTag = genAdversarialJuceUtf8(rng, 16);
    if (iter == 0)
        rawTag = "v1..2.3";
    else if (iter == 1)
        rawTag = "v1.2..3";
    else if (iter == 2)
        rawTag = "v.1.2.3";
    else if (iter == 3)
        rawTag = "v1.2.3.";
    const juce::String tag = toJuceUtf8(rawTag);
    const auto parsedVersion = versionFromTag(tag);
    if (parsedVersion.isNotEmpty() && (!isStrictSemver(parsedVersion) || tag != "v" + parsedVersion)) {
        detail = "versionFromTag accepted non-semver tag=" + roompbt::escapeForLog(rawTag) +
                 " returned=" + roompbt::escapeForLog(toStdUtf8(parsedVersion));
        return false;
    }

    // 3) Valid SHA-256 digest normalizes to lowercase.
    const auto validDigest = genValidHexDigest(rng, true);
    const auto checked = checkedDigest(validDigest);
    if (checked != validDigest.toLowerCase() || !isLowerHex64(checked)) {
        detail = "valid digest failed normalization: " + roompbt::escapeForLog(toStdUtf8(validDigest));
        return false;
    }

    // 4) Mutated/invalid digest MUST NEVER be accepted.
    juce::String badDigest = validDigest;
    const int mutation = rng.genInt<int>(0, 4);
    if (mutation == 0) {
        badDigest = badDigest.dropLastCharacters(rng.genInt<int>(1, 10));
    } else if (mutation == 1) {
        badDigest += "a";
    } else if (mutation == 2) {
        static constexpr char kNonHex[] = "gGzZ !-\n\t";
        const int pos = rng.genInt<int>(0, 63);
        const char badCh = kNonHex[rng.nextU64() % (sizeof(kNonHex) - 1)];
        badDigest = badDigest.substring(0, pos) + juce::String::charToString(badCh) + badDigest.substring(pos + 1);
    } else if (mutation == 3) {
        badDigest = toJuceUtf8(genAdversarialJuceUtf8(rng, 24));
        if (badDigest.length() == 64 && badDigest.containsOnly("0123456789abcdefABCDEF"))
            badDigest = "invalid";
    } else {
        badDigest = "sha256:" + validDigest;
    }
    if (checkedDigest(badDigest).isNotEmpty()) {
        detail = "invalid digest accepted: " + roompbt::escapeForLog(toStdUtf8(badDigest));
        return false;
    }
    return true;
}

bool propReleaseUpdateAdversarialJsonApi(roompbt::Rng& rng, size_t, std::string& detail)
{
    using namespace ReleaseUpdate;

    const juce::String targetAsset = rng.genBool() ? macInstallerName : windowsPortableName;
    const juce::String otherAsset = targetAsset == macInstallerName ? windowsInstallerName : macInstallerName;

    Response resp;
    static constexpr int kStatuses[] = {0, 200, 301, 302, 403, 404, 429, 500};
    resp.status = kStatuses[rng.nextU64() % (sizeof(kStatuses) / sizeof(kStatuses[0]))];

    try {
        if (rng.chance(1, 2)) {
            // Structured JSON with potentially invalid/mismatched digests or wrong asset names.
            const auto validDigest = genValidHexDigest(rng, true);
            const int digestCase = rng.genInt<int>(0, 4);
            juce::String targetDigestField;
            juce::String expectedDigest;
            if (digestCase == 0) {
                targetDigestField = "sha256:" + validDigest;
                expectedDigest = validDigest.toLowerCase();
            } else if (digestCase == 1) {
                targetDigestField = "sha512:" + validDigest;
            } else if (digestCase == 2) {
                targetDigestField = "sha256:" + validDigest.dropLastCharacters(1);
            } else if (digestCase == 3) {
                targetDigestField = validDigest;
            } else {
                targetDigestField = "sha256:" + validDigest.substring(0, 10) + "zz" + validDigest.substring(12);
            }

            const bool includeTarget = rng.genBool();
            juce::String assetsJson =
                "[{\"name\":\"" + otherAsset + "\",\"digest\":\"sha256:" + genValidHexDigest(rng, false) + "\"}";
            if (includeTarget) {
                assetsJson += ",{\"name\":\"" + targetAsset + "\",\"digest\":\"" + targetDigestField + "\"}";
            } else {
                expectedDigest.clear();
            }
            assetsJson += "]";

            resp.body = "{\"tag_name\":\"v1.2.3\",\"body\":\"notes\",\"assets\":" + assetsJson + "}";
            const auto release = parseApi(resp, targetAsset);
            if (resp.status != 200) {
                if (release.version.isNotEmpty() || release.digest.isNotEmpty()) {
                    detail = "non-200 parseApi returned non-empty Release";
                    return false;
                }
            } else {
                if (release.digest != expectedDigest) {
                    detail = "parseApi digest mismatch: expected=" + roompbt::escapeForLog(toStdUtf8(expectedDigest)) +
                             " got=" + roompbt::escapeForLog(toStdUtf8(release.digest));
                    return false;
                }
                if (release.digest.isNotEmpty() && !isLowerHex64(release.digest)) {
                    detail = "parseApi returned non-hex64 digest=" + roompbt::escapeForLog(toStdUtf8(release.digest));
                    return false;
                }
            }
        } else {
            // Arbitrary adversarial JSON body.
            resp.body = toJuceUtf8(genAdversarialJuceUtf8(rng, 48));
            const auto release = parseApi(resp, targetAsset);
            if (release.digest.isNotEmpty() && !isLowerHex64(release.digest)) {
                detail =
                    "adversarial parseApi returned invalid digest=" + roompbt::escapeForLog(toStdUtf8(release.digest));
                return false;
            }
            if (release.version.isNotEmpty() && !isStrictSemver(release.version)) {
                detail = "adversarial parseApi returned non-semver version=" +
                         roompbt::escapeForLog(toStdUtf8(release.version));
                return false;
            }
            (void)versionFromRedirect(resp);
            (void)isRateLimited(resp);
        }
    } catch (const std::exception& e) {
        detail = std::string("unexpected exception: ") + e.what();
        return false;
    } catch (...) {
        detail = "unexpected unknown exception";
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    const auto cfg = roompbt::parseConfig(argc, argv, kMinIters);
    roompbt::Runner runner(cfg);

    // Group 1: RoomInvite.h
    runner.forAll("invite_paired_wrapper_round_trip", propInvitePairedWrapperRoundTrip,
                  std::max<size_t>(cfg.iterations, 400));
    runner.forAll("invite_clipboard_noise_extraction", propInviteClipboardNoiseExtraction,
                  std::max<size_t>(cfg.iterations, 400));
    runner.forAll("invite_short_code_round_trip", propInviteShortCodeRoundTrip, std::max<size_t>(cfg.iterations, 400));
    runner.forAll("invite_adversarial_no_crash", propInviteAdversarialNoCrash, std::max<size_t>(cfg.iterations, 400));

    // Group 2: RoomServerAddress.h
    runner.forAll("server_address_host_port_round_trip", propServerAddressHostPortRoundTrip,
                  std::max<size_t>(cfg.iterations, 400));
    runner.forAll("server_address_ipv6_round_trip", propServerAddressIpv6RoundTrip,
                  std::max<size_t>(cfg.iterations, 300));
    runner.forAll("server_address_adversarial", propServerAddressAdversarial, std::max<size_t>(cfg.iterations, 500));

    // Group 3: RoomPendingPeers.h
    runner.forAll("pending_peers_single_group_model", propPendingPeersSingleGroupModel,
                  std::max<size_t>(cfg.iterations, 400));
    runner.forAll("pending_peers_multi_group_model", propPendingPeersMultiGroupModel,
                  std::max<size_t>(cfg.iterations, 400));

    // Group 4: ReleaseUpdate.h
    runner.forAll("release_update_zip_entry_security", propReleaseUpdateZipEntrySecurity,
                  std::max<size_t>(cfg.iterations, 500));
    runner.forAll("release_update_tag_and_digest", propReleaseUpdateTagAndDigest,
                  std::max<size_t>(cfg.iterations, 400));
    runner.forAll("release_update_adversarial_json_api", propReleaseUpdateAdversarialJsonApi,
                  std::max<size_t>(cfg.iterations, 400));

    return runner.finish("room_pbt_juce");
}
