#include "../Source/RoomInvite.h"
#include <iostream>

int main()
{
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << label << '\n';
        return condition;
    };

    bool ok = true;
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
    ok &= check(RoomInvite::isParameterLink(juce::URL("https://go.sonobus.net/sblaunch?s=a.example&g=My%20Room")), "legacy HTTPS link");
    ok &= check(RoomInvite::isParameterLink(juce::URL("http://go.sonobus.net/sblaunch?s=a.example&g=My%20Room")), "legacy HTTP link");
    ok &= check(RoomInvite::isParameterLink(juce::URL("sonobus://a.example:10999/?g=My%20Room")), "legacy native link");
    ok &= check(!RoomInvite::isParameterLink(juce::URL("https://example.org/sblaunch?g=Room")), "unrelated site");
    ok &= check(!RoomInvite::isParameterLink(juce::URL("https://go.sonobus.net/sblaunch?g=")), "empty legacy group");
    const juce::URL protectedInvite(RoomInvite::parameterLink("localhost", 10999, "My Room", "p&ss", false));
    ok &= check(protectedInvite.getScheme() == "sonoroom" && RoomInvite::isParameterLink(protectedInvite),
                "protected room uses a native invite");
    ok &= check(protectedInvite.getParameterValues() == juce::StringArray { "localhost:10999", "My Room", "p&ss" },
                "native invite preserves encoded connection details");
    ok &= check(RoomInvite::extractLink("Join us: " + protectedInvite.toString(true)) == protectedInvite.toString(true),
                "extracts a protected native invite from clipboard text");
    const juce::String legacyLink("http://go.sonobus.net/sblaunch?s=a.example&g=My%20Room");
    ok &= check(RoomInvite::extractLink("Share this link with others to connect with SonoBus: \n" + legacyLink + "\n") == legacyLink,
                "extracts the link copied by Advanced");
    ok &= check(RoomInvite::extractLink("Share this link with others to connect with SonoBus: " + legacyLink) == legacyLink,
                "extracts the link after single-line clipboard paste");
    const juce::String secureLink("https://go.sonobus.net/sblaunch?s=a.example&g=My%20Room");
    ok &= check(RoomInvite::extractLink(juce::String::fromUTF8(u8"邀请：") + secureLink) == secureLink,
                "extracts an HTTPS invite immediately after CJK text");
    ok &= check(RoomInvite::extractLink("Join us: sonoroom://join/AB234") == "sonoroom://join/AB234", "extracts native links");
    ok &= check(RoomInvite::extractLink("Please join this room").isEmpty(), "does not treat prose as a code");
    return ok ? 0 : 1;
}
