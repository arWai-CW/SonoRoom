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

    const juce::File zhHantFile(juce::String::fromUTF8(argv[1]));
    const juce::LocalisedStrings strings(zhHantFile, true);
    const juce::LocalisedStrings zhHans(zhHantFile.getSiblingFile("localized_zh-hans.txt"), true);
    const juce::LocalisedStrings ja(zhHantFile.getSiblingFile("localized_ja.txt"), true);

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

    const char* coreUiKeys[] = {
        // P3-3 Multitrack Recording
        "REC",
        "Multitrack Recording",
        "Changes apply to next take",
        "Output Folder",
        "Choose...",
        "Choose default recording folder",
        "Open recording folder",
        "Stems",
        "Master Mix",
        "Self",
        "Remote Peers",
        "Shared Aux 1",
        "Shared Aux 2",
        "Mix-Minus Self",
        "Format",
        "WAV 24-bit (Lossless)",
        "WAV 16-bit (Lossless)",
        "FLAC 24-bit (Lossless)",
        "FLAC 16-bit (Lossless)",
        "Recording Format",
        "Behavior",
        "Self Pre-FX",
        "Record your dry input before inserts",
        "Mute Self -> Silence",
        "Write silence to Self stem while muted",
        "Open folder on stop",
        "Reveal the take folder when recording stops",
        "Select Recording Folder",
        "Start one-click multitrack recording",
        "Stop multitrack recording",
        "Stop multitrack recording (%1 stems)",
        "Open Recording Folder",
        "Recording Settings",
        "Multitrack recording settings",
        "Dropped samples:",
        "Open last recording folder: ",
        "Open recording folder: ",
        "No recording folder yet",
        "Saved %1 stems to %2",
        "Saved stems to ",
        "Recording stopped",
        "Could not start recording",
        "No recording directory configured",
        "Could not create recording directory: ",
        "Recording is active. Your recording will be stopped and saved before quitting. Are you sure you want to quit?",
        // P3-1 Mix Snapshots & Room Lock
        "Snaps",
        "Mix Snapshots",
        "Save or recall member mix ratio snapshots",
        "Save Mix Snapshot...",
        "Include Self & Aux Buses",
        "(No saved snapshots)",
        "Saved mix snapshot: ",
        "Failed to save mix snapshot: ",
        "Deleted mix snapshot: ",
        "Failed to delete mix snapshot: ",
        "Overwrite",
        "Save Mix Snapshot",
        "Enter a name for this mix ratio snapshot:",
        "Mix",
        "Failed to load mix snapshot: ",
        "Apply Mix Snapshot",
        "Applied snapshot: %1 (%2 peers)",
        "Lock room (prevent new members from joining)",
        "Room unlocked",
        "Room locked by ",
        "Room locked",
        "Unable to change room lock",
        "Unknown",
        "Room is locked by ",
        // Live Smooth, FX Chain Presets, A/B, Aux 2, VCA
        "Live Smooth",
        "Live Smooth glides fader changes to prevent accidental jumps",
        "Smooth Time",
        "FX Chain",
        "Save FX Chain Preset",
        "Save FX Chain Preset...",
        "Load FX Chain Preset",
        "Enter a name for this FX chain preset:",
        "(No saved presets)",
        "Insert A/B Switch",
        "Aux 2 Send",
        "Aux 2 Return",
        "VCA Group",
        "Assign VCA Group",
        "Show / Hide VCA group faders (A / B / C / D)",
        // Metronome Tap Tempo, Sound Presets & Subdivisions
        "Tap",
        "Tap Tempo",
        "Tap Tempo (T)",
        "Subdivision",
        "Metronome Subdivision",
        "Sound",
        "Metronome Sound",
        "Classic Click",
        "Woodblock",
        "Rimshot",
        "Digital Beep",
        "Remote",
        "Remote Metronome",
    };

    const char* coreUtf8Keys[] = {
        "Recording active \xE2\x80\x94 click to stop",
        "Room locked \xE2\x80\x94 click to unlock",
        "Room locked \xE2\x80\x94 new members blocked",
        "Room locked \xE2\x80\x94 blocked ",
        "Insert A/B (A active \xE2\x80\x94 click to switch to B)",
        "Insert A/B (B active \xE2\x80\x94 click to switch to A)",
        "Stream inserts \xC2\xB7 OBS stream only (pre-fader)",
    };

    const std::pair<const char*, const juce::LocalisedStrings*> coreLocales[] = {
        {"zh-hant", &strings},
        {"zh-hans", &zhHans},
        {"ja", &ja},
    };
    for (const auto& [localeName, dict] : coreLocales) {
        for (const auto* key : coreUiKeys) {
            if (dict->translate(key) == key) {
                std::cerr << localeName << " missing: " << key << '\n';
                ok = false;
            }
        }
        for (const auto* raw : coreUtf8Keys) {
            const auto key = juce::String::fromUTF8(raw);
            if (dict->translate(key) == key) {
                std::cerr << localeName << " missing UTF-8: " << key << '\n';
                ok = false;
            }
        }
    }

    // Verify exact key parity and non-empty values across zh-hant, zh-hans, and ja.
    const auto& mZhHant = strings.getMappings();
    const auto& mZhHans = zhHans.getMappings();
    const auto& mJa = ja.getMappings();
    const auto checkParity = [&](const char* srcName, const juce::StringPairArray& src, const char* dstName,
                                 const juce::StringPairArray& dst) {
        const auto& keys = src.getAllKeys();
        for (int i = 0; i < keys.size(); ++i) {
            const auto& k = keys[i];
            if (src.getValue(k, {}).isEmpty()) {
                std::cerr << srcName << " has empty value for: " << k << '\n';
                ok = false;
            }
            if (!dst.containsKey(k)) {
                std::cerr << dstName << " missing key from " << srcName << ": " << k << '\n';
                ok = false;
            }
        }
    };
    checkParity("zh-hant", mZhHant, "zh-hans", mZhHans);
    checkParity("zh-hant", mZhHant, "ja", mJa);
    checkParity("zh-hans", mZhHans, "zh-hant", mZhHant);
    checkParity("ja", mJa, "zh-hant", mZhHant);

    const auto receivePlugin = juce::String::fromUTF8("Receive Plugin\xE2\x80\xA6");
    ok &= check(strings.translate(receivePlugin) == juce::String::fromUTF8("接收插件…"), "UTF-8 receive plugin label");
    const auto masterScope = juce::String::fromUTF8("Master inserts \xC2\xB7 Main output only (pre-fader)");
    ok &= check(strings.translate(masterScope) == juce::String::fromUTF8("主控插入效果 · 僅套用於主輸出（推子前）"),
                "Master insert scope translated");
    ok &= check(strings.translate("Up") != strings.translate("Move up"), "receive reordering differs from upload");

    return ok ? 0 : 1;
}
