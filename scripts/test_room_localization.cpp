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
                            "Get VB-CABLE", "Mixer", "Master / FX", "Main output level",
                            "Join a room to see participant strips.", "Pan all channels for this participant",
                            "Receive Plugin", "Move up", "Move down", "Bypassed", "Total latency:",
                            "System Default", "Decrease tempo by 1 BPM", "Double-click to type an exact dB value",
                            "Increase tempo by 1 BPM", "Mute in stream", "Stream", "Tempo in BPM (click to type, +/- to nudge)",
                            "LOBBY", "Leave Room", "Jitter buffer", "Copy Link", "View Only", "Waiting for room membership",
                            "Time Signature", "Metronome Time Signature", "No Accent",
                            "Save", "Channel effect presets...", "No saved presets",
                            "Save Channel Effect Preset", "Saved preset:", "Loaded preset:", "Deleted preset:",
                            "After installing, reopen Audio Settings or restart SonoRoom. Select CABLE Input here and CABLE Output as Audio Input Capture in OBS.",
                            "Inputs", "In", "Active", "Multi", "All On", "Solo this input (mute others)",
                            "Mute this input", "Unmute all inputs",
                            "Peak level (click to reset)",
                            "Integrated Loudness (INT LUFS) - click to reset",
                            "Reconnect", "Reconnect peer", "Reconnecting peer...", "Rebuild room",
                            "Rebuild room connection in place", "Rebuilding room connection...",
                            "Room connection rebuilt.", "Failed to rebuild room: ",
                            "Not connected to a room", "Could not reset the local connection",
                            "Low Latency", "Chat", "Session mode", "Relay", "(unavailable)",
                            "Switching...", "Direct (Failed)", "Relay (Failed)",
                            "Connection failed", "Connection failed. Click to choose Auto, Direct, or Relay.",
                            "Auto transport", "Manual transport: Direct", "Manual transport: Relay",
                            "Click to choose transport mode",
                            "Low Latency is best for music practice. Chat keeps conversation stable over unstable networks (up to 300 ms). The room shares one mode." })
        ok &= check(strings.translate(key) != key, key);

    const auto receivePlugin = juce::String::fromUTF8("Receive Plugin\xE2\x80\xA6");
    ok &= check(strings.translate(receivePlugin) == juce::String::fromUTF8("接收插件…"), "UTF-8 receive plugin label");
    const auto masterScope = juce::String::fromUTF8("Master inserts \xC2\xB7 Main output only (pre-fader)");
    ok &= check(strings.translate(masterScope) == juce::String::fromUTF8("主控插入效果 · 僅套用於主輸出（推子前）"),
                "Master insert scope translated");
    ok &= check(strings.translate("Up") != strings.translate("Move up"), "receive reordering differs from upload");

    return ok ? 0 : 1;
}
