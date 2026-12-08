#include "../Source/RoomLocalization.h"
#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 1;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << label << '\n';
        return condition;
    };

    using RoomLocalization::resourceLocale;
    bool ok = true;
    ok &= check(resourceLocale("zh-TW") == "zh-hant", "Taiwan locale");
    ok &= check(resourceLocale("zh_HK") == "zh-hant", "Hong Kong locale");
    ok &= check(resourceLocale("zh-MO") == "zh-hant", "Macao locale");
    ok &= check(resourceLocale("zh-Hant") == "zh-hant", "traditional script");
    ok &= check(resourceLocale("zh-Hant-US") == "zh-hant", "traditional script takes precedence");
    ok &= check(resourceLocale("zh-Hans-HK") == "zh-hans", "simplified script takes precedence");
    ok &= check(resourceLocale("zh-CN", "TW") == "zh-hans", "display locale takes precedence over format region");
    ok &= check(resourceLocale("zh", "TW") == "zh-hant", "use region for language-only locale");
    ok &= check(resourceLocale("zh") == "zh-hans", "simplified Chinese fallback");
    ok &= check(resourceLocale("pt-BR") == "pt-BR", "unrelated locale unchanged");

    const juce::LocalisedStrings strings(juce::File(juce::String::fromUTF8(argv[1])), true);
    for (const auto* key : { "Chinese (Traditional)", "Create room", "Your name", "Lobby", "Shared reverb",
                            "Audio Settings", "Audio device type:", "Sample rate:", "Audio Buffer Size:",
                            "Active Input Channels:", "Automatic safe latency", "Control Panel", "Direct", "Relayed",
                            "Estimated incoming audio latency", "Copy code", "Code copied.", "Est. audio RTT",
                            "Audio RTT", "Network ping (RTT)", "Fixed", "Initial Auto",
                            "Dropped", "Resent", "Est. latency", "Recent lost blocks", "Up", "Down",
                            "Get VB-CABLE",
                            "After installing, reopen Audio Settings or restart SonoRoom. Select CABLE Input here and CABLE Output as Audio Input Capture in OBS." })
        ok &= check(strings.translate(key) != key, key);

    return ok ? 0 : 1;
}
