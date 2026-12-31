// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomFxChainPreset.h"
#include "../Source/RoomMixSnapshot.h"
#include "../Source/RoomXmlHelpers.h"

#include <cassert>
#include <iostream>
#include <string>

int main()
{
    // 1. trim
    assert(roomxml::trim("") == "");
    assert(roomxml::trim("   \t\r\n  ") == "");
    assert(roomxml::trim(" \t hello world \r\n ") == "hello world");
    assert(roomxml::trim("plain") == "plain");

    // 2. sanitizeFileName with custom fallback, illegal chars, dots, and 80-char truncation
    assert(roomxml::sanitizeFileName("   ", "custom") == "custom");
    assert(roomxml::sanitizeFileName("...", "fallback_name") == "fallback_name");
    assert(roomxml::sanitizeFileName("", "") == "");
    assert(roomxml::sanitizeFileName("   ", nullptr) == "");
    assert(roomxml::sanitizeFileName("Vocal: Warm / Bright? *\"<>|", "x") == "Vocal__Warm___Bright_______");
    assert(roomxml::sanitizeFileName("  ...hidden...  ", "x") == "hidden");
    const std::string longName(120, 'a');
    assert(roomxml::sanitizeFileName(longName, "x") == std::string(80, 'a'));

    // Namespace-specific default fallbacks preserved
    assert(roomfxchain::sanitizeFileName("   ") == "preset");
    assert(roommixsnapshot::sanitizeFileName("   ") == "snapshot");

    // 3. escapeXmlAttr & unescapeXmlAttr
    const std::string raw = R"(A & B <tag> "quote" 'apos')";
    const std::string escaped = roomxml::escapeXmlAttr(raw);
    assert(escaped == "A &amp; B &lt;tag&gt; &quot;quote&quot; &apos;apos&apos;");
    assert(roomxml::unescapeXmlAttr(escaped) == raw);
    assert(roomxml::unescapeXmlAttr("keep &unknown; and trailing &") == "keep &unknown; and trailing &");

    // 4. extractXmlAttr: multiple suffix collisions
    const std::string multiSuffixTag = R"(<Tag fooName="first" barName="second" userName="third" name="target"/>)";
    assert(roomxml::extractXmlAttr(multiSuffixTag, "name") == "target");
    assert(roomfxchain::extractXmlAttr(multiSuffixTag, "name") == "target");
    assert(roommixsnapshot::extractXmlAttr(multiSuffixTag, "name") == "target");

    // 5. extractXmlAttr: tab and newline whitespace separators
    const std::string tabNewlineTag = "<Tag\tfooName=\"wrong\"\nbarName=\"alsoWrong\"\r\n\tname=\"tab &amp; nl\"/>";
    assert(roomxml::extractXmlAttr(tabNewlineTag, "name") == "tab & nl");
    assert(roomfxchain::extractXmlAttr(tabNewlineTag, "name") == "tab & nl");
    assert(roommixsnapshot::extractXmlAttr(tabNewlineTag, "name") == "tab & nl");

    // 6. extractXmlAttr: attribute at start of string, missing attribute, unclosed quote
    assert(roomxml::extractXmlAttr("name=\"leading\"", "name") == "leading");
    assert(roomxml::extractXmlAttr("<Tag fooName=\"onlySuffix\"/>", "name").empty());
    assert(roomxml::extractXmlAttr("<Tag name=\"unclosed>", "name").empty());

    // 7. FxChainPreset deserialization with suffix collision and newline-separated attributes
    const std::string fxXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<FxChainPreset\tdisplayName=\"Wrong\"\nversion=\"1\"\tname=\"Real Preset\">\n"
        "  <Slot index=\"0\" oldState=\"bad\"\tbypassed=\"1\"\nstate=\"AA==\"\tpluginXml=\"&lt;P/&gt;\"/>\n"
        "</FxChainPreset>\n";
    roomfxchain::FxChainPresetData fxData;
    assert(roomfxchain::deserializeXml(fxXml, fxData));
    assert(fxData.name == "Real Preset");
    assert(fxData.slots.size() == 1);
    assert(fxData.slots[0].bypassed);
    assert(fxData.slots[0].stateBase64 == "AA==");
    assert(fxData.slots[0].pluginXml == "<P/>");

    std::cout << "test_room_xml_helpers PASSED\n";
    return 0;
}
