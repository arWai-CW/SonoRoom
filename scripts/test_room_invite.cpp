#include "../Source/RoomInvite.h"
#include "../Source/RoomAudioFormat.h"
#include "../Source/RoomServerAddress.h"
#include <iostream>

int main()
{
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << label << '\n';
        return condition;
    };

    bool ok = true;
    ok &= check(RoomAudioFormat::bandwidthKbps(128000, 0, 48000) == 128, "Opus bandwidth is its encoded bitrate");
    ok &= check(RoomAudioFormat::bandwidthKbps(0, 2, 48000) == 768, "PCM 16-bit bandwidth at 48 kHz");
    ok &= check(RoomAudioFormat::bandwidthKbps(0, 3, 48000) == 1152, "PCM 24-bit bandwidth at 48 kHz");
    ok &= check(RoomInvite::parseCode("  ab-234  ") == "AB-234", "bare code");
    ok &= check(RoomInvite::parseCode("\"sonoroom://join/AB234\"") == "AB234", "quoted command-line link");
    ok &= check(RoomInvite::parseCode("SONOROOM://JOIN/ab234") == "AB234", "scheme casing");
    ok &= check(RoomInvite::parseCode("sonoroom://join/").isEmpty(), "missing code");
    ok &= check(RoomInvite::parseCode("sonoroom://elsewhere/AB234").isEmpty(), "invalid route");
    ok &= check(RoomInvite::parseCode("sonoroom://join/AB234?server=example.org").isEmpty(), "extra parameters");
    ok &= check(RoomInvite::parseCode("sonoroom://join/AB234/OTHER").isEmpty(), "extra path");
    ok &= check(RoomInvite::parseCode("abcdefghijklmnopqrstuvwxyz0123456789").isEmpty(), "overlong code");
    const auto generated = RoomInvite::createCode();
    ok &= check(generated.length() == 8 && generated.containsOnly(RoomInvite::codeCharacters), "generated code");
    ok &= check(RoomInvite::parseCode(RoomInvite::link(generated)) == generated, "generated invite round trip");
    const auto created = RoomInvite::parseShortInvite(RoomInvite::shareableCode(generated, { "your-server.example", 11000 }));
    ok &= check(created.code == generated && created.server.host == "your-server.example"
                && created.server.port == 11000, "generated room clipboard invite includes the current server");
    ok &= check(RoomInvite::isParameterLink(juce::URL("https://go.sonobus.net/sblaunch?s=a.example&g=My%20Room")), "legacy HTTPS link");
    ok &= check(RoomInvite::isParameterLink(juce::URL("http://go.sonobus.net/sblaunch?s=a.example&g=My%20Room")), "legacy HTTP link");
    ok &= check(RoomInvite::isParameterLink(juce::URL("sonobus://a.example:10999/?g=My%20Room")), "legacy native link");
    ok &= check(!RoomInvite::isParameterLink(juce::URL("https://example.org/sblaunch?g=Room")), "unrelated site");
    ok &= check(!RoomInvite::isParameterLink(juce::URL("https://go.sonobus.net/sblaunch?g=")), "empty legacy group");
    const juce::URL protectedInvite(RoomInvite::parameterLink("My Room", "p&ss", false));
    ok &= check(protectedInvite.getScheme() == "sonoroom" && RoomInvite::isParameterLink(protectedInvite),
                "protected room uses a native invite");
    ok &= check(protectedInvite.getParameterValues() == juce::StringArray { "My Room", "p&ss" }
                && !protectedInvite.getParameterNames().contains("s"),
                "native invite preserves room details without disclosing the address");
    ok &= check(RoomInvite::extractLink("Join us: " + protectedInvite.toString(true)) == protectedInvite.toString(true),
                "extracts a protected native invite from clipboard text");
    const juce::String legacyLink("http://go.sonobus.net/sblaunch?s=a.example&g=My%20Room");
    ok &= check(RoomInvite::extractLink("Share this link with others to connect with SonoBus: \n" + legacyLink + "\n") == legacyLink,
                "extracts the link copied by Advanced");
    ok &= check(RoomInvite::extractLink("Share this link with others to connect with SonoBus: " + legacyLink) == legacyLink,
                "extracts the link after single-line clipboard paste");
    const juce::String secureLink("https://go.sonobus.net/sblaunch?s=a.example&g=My%20Room");
    ok &= check(RoomInvite::extractLink(juce::String::fromUTF8("\xe9\x82\x80\xe8\xaf\xb7\xef\xbc\x9a") + secureLink) == secureLink,
                "extracts an HTTPS invite immediately after CJK text");
    const auto quotedInvite = RoomInvite::parameterLink("My Room", "p&ss)", false);
    const juce::URL unquotedInvite(RoomInvite::extractLink("\"" + quotedInvite + "\""));
    ok &= check(unquotedInvite.getParameterValues() == juce::StringArray { "My Room", "p&ss)" },
                "removes wrapping quotes without stripping password punctuation");
    ok &= check(RoomInvite::extractLink(juce::String::fromUTF8("\xe2\x80\x9c") + secureLink
                + juce::String::fromUTF8("\xe2\x80\x9d")) == secureLink, "removes curly quotes");
    ok &= check(RoomInvite::extractLink(juce::String::fromUTF8("\xe3\x80\x8c") + secureLink
                + juce::String::fromUTF8("\xe3\x80\x8d")) == secureLink, "removes corner brackets");
    ok &= check(RoomInvite::extractLink("<(" + secureLink + ")>") == secureLink, "removes nested closing brackets");
    const auto parenPasswordLink = secureLink + "&p=secret)";
    ok &= check(RoomInvite::extractLink("Join us: " + parenPasswordLink) == parenPasswordLink,
                "preserves an unmatched closing parenthesis in a legacy password");
    ok &= check(RoomInvite::extractLink("Join us: (" + parenPasswordLink + ")") == parenPasswordLink,
                "removes only the matching wrapper around a legacy link");
    ok &= check(RoomInvite::extractLink("Join us: sonoroom://join/AB234") == "sonoroom://join/AB234", "extracts native links");
    ok &= check(RoomInvite::extractLink("Please join this room").isEmpty(), "does not treat prose as a code");
    const auto defaultAddress = RoomServerAddress::parse(" your-server.example ");
    ok &= check(defaultAddress.host == "your-server.example" && defaultAddress.port == 10998
                && defaultAddress.toString() == "your-server.example", "user host with default port");
    ok &= check(RoomInvite::shareableCode("AB234", defaultAddress) == "room:AB234@your-server.example",
                "room code omits default port");
    const auto customAddress = RoomServerAddress::parse("your-server.example:10999");
    ok &= check(customAddress.host == "your-server.example" && customAddress.port == 10999
                && customAddress.toString() == "your-server.example:10999", "user host with custom port");
    const auto customLink = RoomInvite::link("AB234", customAddress);
    ok &= check(customLink == "sonoroom://join/AB234@your-server.example:10999", "link carries custom port");
    ok &= check(RoomInvite::clipboardInvite("alice@example.com", false).isEmpty()
                && RoomInvite::clipboardInvite("alice@example.com", true).isEmpty()
                && RoomInvite::parseShortInvite("alice@example.com").code.isEmpty(),
                "email is not a room invite");
    const auto combinedCode = RoomInvite::shareableCode("AB234", customAddress);
    ok &= check(RoomInvite::clipboardInvite(combinedCode, false).isEmpty()
                && RoomInvite::clipboardInvite(combinedCode, true) == combinedCode,
                "combined codes require an explicit paste");
    ok &= check(RoomInvite::clipboardInvite("Join us: " + customLink, false) == customLink,
                "startup accepts full SonoRoom links");
    ok &= check(RoomInvite::clipboardInvite(secureLink, false).isEmpty()
                && RoomInvite::clipboardInvite(secureLink, true) == secureLink,
                "legacy links require an explicit paste");
    const juce::TemporaryFile clipboardPreference;
    const auto& preference = clipboardPreference.getFile();
    ok &= check(RoomInvite::shouldOpenClipboardInvite(preference, "first-fingerprint"),
                "first clipboard invite opens");
    ok &= check(!RoomInvite::shouldOpenClipboardInvite(juce::File(preference.getFullPathName()), "first-fingerprint"),
                "persisted clipboard invite does not reopen on launch");
    ok &= check(RoomInvite::shouldOpenClipboardInvite(preference, "new-fingerprint")
                && !RoomInvite::shouldOpenClipboardInvite(preference, "new-fingerprint"),
                "new clipboard invite replaces the remembered one");
    for (const auto& text : { customLink, RoomInvite::shareableCode("ab234", customAddress),
                             RoomInvite::extractLink("Join us: (" + customLink + ")") }) {
        const auto invite = RoomInvite::parseShortInvite(text);
        ok &= check(invite.code == "AB234" && invite.server.toString() == customAddress.toString(),
                    "round-trip embedded server");
    }
    const auto legacyInvite = RoomInvite::parseShortInvite("sonoroom://join/AB234");
    ok &= check(legacyInvite.code == "AB234" && !legacyInvite.server, "old link uses manually entered server");
    const auto defaultInvite = RoomInvite::parseShortInvite("room:AB234@your-server.example");
    ok &= check(defaultInvite.code == "AB234" && defaultInvite.server.port == 10998, "embedded default port");
    for (const auto* text : { "room:AB234@", "room:@your-server.example", "room:AB234@your-server.example:0",
                             "room:AB234@your-server.example@other.example", "room:AB234@your-server.example/path",
                             "room:AB234@your-server.example?g=Other" })
        ok &= check(RoomInvite::parseShortInvite(text).code.isEmpty(), "malformed embedded address is rejected");
    const juce::URL advancedInvite(RoomInvite::parameterLink("My Room", "secret", true, customAddress));
    ok &= check(RoomInvite::isParameterLink(advancedInvite)
                && advancedInvite.getParameterValues()[advancedInvite.getParameterNames().indexOf("server")]
                       == customAddress.toString(), "advanced link carries server parameter");
    RoomInvite::ParameterInvite parsedAdvanced;
    ok &=
        check(RoomInvite::parseParameterLink(advancedInvite, parsedAdvanced) && parsedAdvanced.groupName == "My Room" &&
                  parsedAdvanced.groupPassword == "secret" && parsedAdvanced.groupIsPublic &&
                  parsedAdvanced.server.host == customAddress.host && parsedAdvanced.server.port == customAddress.port,
              "parseParameterLink extracts group, password, public flag, and server");
    RoomInvite::ParameterInvite parsedBadServer;
    ok &= check(
        !RoomInvite::parseParameterLink(juce::URL("sonoroom://join?g=My%20Room&server=bad:99999"), parsedBadServer),
        "parseParameterLink rejects invalid server parameter");
    RoomInvite::ParameterInvite parsedLegacy;
    ok &= check(RoomInvite::parseParameterLink(
                    juce::URL("https://go.sonobus.net/sblaunch?s=a.example&g=My%20Room&p=pw"), parsedLegacy) &&
                    parsedLegacy.groupName == "My Room" && parsedLegacy.groupPassword == "pw" &&
                    !parsedLegacy.groupIsPublic && !parsedLegacy.server,
                "parseParameterLink parses legacy parameter links");
    for (const auto* address : { "", " :10998", "your-server.example:", "your-server.example:0",
                                "your-server.example:65536", "your-server.example:2x", "https://your-server.example",
                                "your-server.example:9999999999999999" })
        ok &= check(!RoomServerAddress::parse(address), "missing or invalid server must not fall back to a default");

    // Room share state across all room types:
    // 1. Short-code private room without password.
    const auto shortShare = RoomInvite::buildRoomShareState("AB234567", {}, false, customAddress);
    ok &= check(shortShare.shortInvite && !shortShare.hasPassword && !shortShare.isPublic, "short room flags");
    ok &= check(shortShare.shareableCode == "room:AB234567@your-server.example:10999", "short room code");
    ok &= check(shortShare.linkWithPassword == "sonoroom://join/AB234567@your-server.example:10999" &&
                    shortShare.linkWithoutPassword == shortShare.linkWithPassword,
                "short room link");

    // 2. Password-protected room (including short-code-shaped name) produces both with-password and without-password
    // links.
    const auto pwShare = RoomInvite::buildRoomShareState("AB234567", "s3cr3t", false, customAddress);
    ok &= check(!pwShare.shortInvite && pwShare.hasPassword && !pwShare.isPublic && pwShare.shareableCode.isEmpty(),
                "password room disables short code");
    const juce::URL pwWithUrl(pwShare.linkWithPassword);
    const juce::URL pwWithoutUrl(pwShare.linkWithoutPassword);
    ok &= check(RoomInvite::isParameterLink(pwWithUrl) && pwWithUrl.getParameterNames().contains("p") &&
                    pwWithUrl.getParameterValues()[pwWithUrl.getParameterNames().indexOf("p")] == "s3cr3t",
                "password room with-password link carries password");
    ok &= check(RoomInvite::isParameterLink(pwWithoutUrl) && !pwWithoutUrl.getParameterNames().contains("p") &&
                    pwWithoutUrl.getParameterValues()[pwWithoutUrl.getParameterNames().indexOf("g")] == "AB234567",
                "password room without-password link omits password");

    // 3. Public room without password produces parameter link with public=1.
    const auto pubShare = RoomInvite::buildRoomShareState("Jazz Jam", {}, true, customAddress);
    ok &= check(!pubShare.shortInvite && !pubShare.hasPassword && pubShare.isPublic && pubShare.shareableCode.isEmpty(),
                "public room flags");
    const juce::URL pubUrl(pubShare.linkWithPassword);
    ok &= check(RoomInvite::isParameterLink(pubUrl) && pubUrl.getParameterNames().contains("public") &&
                    pubShare.linkWithPassword == pubShare.linkWithoutPassword,
                "public room link");

    // 4. Custom-name private room without password produces parameter link.
    const auto customShare = RoomInvite::buildRoomShareState("Friday Rehearsal", {}, false, customAddress);
    ok &= check(!customShare.shortInvite && !customShare.hasPassword && !customShare.isPublic &&
                    customShare.shareableCode.isEmpty(),
                "custom private room flags");
    const juce::URL customUrl(customShare.linkWithPassword);
    ok &= check(RoomInvite::isParameterLink(customUrl) &&
                    customUrl.getParameterValues()[customUrl.getParameterNames().indexOf("g")] == "Friday Rehearsal" &&
                    !customUrl.getParameterNames().contains("p") && !customUrl.getParameterNames().contains("public"),
                "custom private room link");

    // 5. Empty room name produces empty state.
    const auto emptyShare = RoomInvite::buildRoomShareState({}, "pw", false, customAddress);
    ok &= check(emptyShare.linkWithPassword.isEmpty() && emptyShare.shareableCode.isEmpty(), "empty room share state");

    return ok ? 0 : 1;
}
