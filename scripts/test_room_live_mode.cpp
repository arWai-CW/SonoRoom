#include "../Source/RoomLiveMode.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>

namespace
{
bool contains(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}

void expectContains(const std::string& text, const std::string& needle, const char* label)
{
    if (!contains(text, needle))
        std::cerr << "FAIL: " << label << " (missing '" << needle << "' in '" << text << "')\n";
    assert(contains(text, needle));
}

void expectNotContains(const std::string& text, const std::string& needle, const char* label)
{
    if (contains(text, needle))
        std::cerr << "FAIL: " << label << " (unexpected '" << needle << "' in '" << text << "')\n";
    assert(!contains(text, needle));
}

void expectEqual(const std::string& actual, const std::string& expected, const char* label)
{
    if (actual != expected)
        std::cerr << "FAIL: " << label << " (got '" << actual << "', expected '" << expected << "')\n";
    assert(actual == expected);
}
} // namespace

int main()
{
    using namespace roomlivemode;

    // Fixed-width masks: three bullets per group / four dot-separated groups,
    // eight bullets for room codes.
    expectEqual(maskedServerAddress(), "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2.\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2."
                                           "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2.\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2",
                 "server mask bytes");
    expectEqual(maskedRoomCode(), "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
                                      "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2",
                 "room code mask bytes");
    assert(maskedServerAddress().size() == 39);
    assert(maskedRoomCode().size() == 24);
    assert(isMaskedServerAddress(maskedServerAddress()));
    assert(isMaskedRoomCode(maskedRoomCode()));

    // Empty values stay empty; non-empty values hide their length.
    expectEqual(maskServerAddress(""), "", "empty server stays empty");
    expectEqual(maskRoomCode(""), "", "empty code stays empty");
    expectEqual(maskServerAddress("a.b:1"), maskedServerAddress(), "short server fixed width");
    expectEqual(maskServerAddress("very-long-subdomain.rehearsal.example.com:10998"), maskedServerAddress(),
                 "long server fixed width");
    expectEqual(maskRoomCode("abc"), maskedRoomCode(), "short code fixed width");
    expectEqual(maskRoomCode("roomABCDEFGHIJKLMNOP"), maskedRoomCode(), "long code fixed width");

    expectEqual(formatServerForDisplay("rehearsal.example.com:10998", false), "rehearsal.example.com:10998",
                 "server shown when live off");
    expectEqual(formatServerForDisplay("rehearsal.example.com:10998", true), maskedServerAddress(),
                 "server masked when live on");
    expectEqual(formatServerForDisplay("", true), "", "empty server masked stays empty");
    expectEqual(formatRoomCodeForDisplay("ABCD1234", false), "ABCD1234", "code shown when live off");
    expectEqual(formatRoomCodeForDisplay("ABCD1234", true), maskedRoomCode(), "code masked when live on");
    expectEqual(formatRoomCodeForDisplay("", true), "", "empty code masked stays empty");

    // Hold-to-peek only reveals while physically held in Live mode.
    PeekState peek;
    assert(!peek.shouldReveal(true));
    peek.press();
    assert(peek.shouldReveal(true));
    assert(!peek.shouldReveal(false));
    peek.release();
    assert(!peek.shouldReveal(true));

    // Status/error sanitization.
    {
        const std::string out = sanitizeText("Could not connect to rehearsal.example.com:10998");
        expectContains(out, maskedServerAddress(), "host:port masked");
        expectNotContains(out, "rehearsal", "host removed");
        expectNotContains(out, "10998", "port removed");
    }
    {
        const std::string out = sanitizeText("Connect failed: 192.0.2.10:10999");
        expectContains(out, maskedServerAddress(), "IPv4:port masked");
        expectNotContains(out, "192.0.2.10", "IPv4 removed");
        expectNotContains(out, "10999", "IPv4 port removed");
    }
    {
        const std::string out = sanitizeText("Local server running (127.0.0.1:10999)");
        expectEqual(out, "Local server running (" + maskedServerAddress() + ")", "local server masked");
    }
    {
        const std::string out = sanitizeText("IPv6 [2001:db8::1]:443 failed");
        expectContains(out, maskedServerAddress(), "IPv6 masked");
        expectNotContains(out, "2001:db8", "IPv6 removed");
        expectNotContains(out, "443", "IPv6 port removed");
    }
    {
        const std::string out = sanitizeText("Bare IPv6 2001:db8::2 failed");
        expectContains(out, maskedServerAddress(), "bare IPv6 masked");
        expectNotContains(out, "2001:db8::2", "bare IPv6 removed");
    }
    {
        const std::string out = sanitizeText("Invite room:ABC123@music.example.org:10998 rejected");
        expectEqual(out, "Invite room:" + maskedRoomCode() + "@" + maskedServerAddress() + " rejected",
                    "invite code and host masked");
    }
    {
        const std::string out = sanitizeText("Joined via sonoroom://join/abcDEF123");
        expectEqual(out, "Joined via " + maskedRoomCode(), "sonoroom invite link masked");
    }
    {
        const std::string out = sanitizeText("Open https://rehearsal.example.com/lobby now");
        expectContains(out, maskedServerAddress(), "URL host masked");
        expectNotContains(out, "rehearsal", "URL host removed");
    }
    {
        const std::string out = sanitizeText("waiting 12:30 for host");
        expectEqual(out, "waiting 12:30 for host", "time not mistaken for host:port");
    }
    {
        const std::string out = sanitizeText("Enter a server address (host[:port])");
        expectEqual(out, "Enter a server address (host[:port])", "placeholder help text untouched");
    }
    {
        const std::string out = sanitizeText("Version 1.2.3 ready");
        expectEqual(out, "Version 1.2.3 ready", "version number untouched");
    }
    assert(containsRawAddress("rehearsal.example.com:10998"));
    assert(containsRawAddress("192.0.2.10"));
    assert(!containsRawAddress("Server address is Hidden"));
    assert(!containsRawAddress(maskedServerAddress()));

    // Policy helpers used by the UI and peer display paths.
    if (shouldAutoCopyInviteOnRoomCreated(true)) {
        std::cerr << "FAIL: auto clipboard must be suppressed in Live mode\n";
        return 1;
    }
    if (!shouldAutoCopyInviteOnRoomCreated(false)) {
        std::cerr << "FAIL: auto clipboard preserved when Live mode is off\n";
        return 1;
    }
    if (!shouldClearHomeCodeOnRoomTransition(true, false) || !shouldClearHomeCodeOnRoomTransition(false, true)) {
        std::cerr << "FAIL: Home code must clear on join and leave transitions\n";
        return 1;
    }
    if (shouldClearHomeCodeOnRoomTransition(false, false) || shouldClearHomeCodeOnRoomTransition(true, true)) {
        std::cerr << "FAIL: Home code cleared without a room transition\n";
        return 1;
    }
    expectEqual(formatPeerAddressForDisplay(true, "peer.example.com", 10998), maskedServerAddress(),
                 "peer fallback masked in Live mode");
    expectEqual(formatPeerAddressForDisplay(false, "peer.example.com", 10998), "peer.example.com:10998",
                 "peer fallback shown when Live mode off");

    std::cout << "room live mode tests passed\n";
    return 0;
}
