#include "../Source/RoomCodecPolicy.h"
#include "../Source/RoomSessionMode.h"
#include <iostream>

int main()
{
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };

    using namespace RoomCodecPolicy;

    Metrics m;
    m.currentFormatIndex = kOpus128Index;
    m.activePeerCount = 2;
    m.secondsSinceLastDrop = 15.0;
    m.secondsSinceFormatChange = 15.0;
    m.dropRatePerSec = 0.0f;
    m.rttMs = 12.0f;
    m.rttStdDevMs = 1.5f;
    check(recommendedFormat(m) == kPcm16Index, "Clean low-RTT link upgrades to PCM 16-bit");

    m.activePeerCount = 5;
    check(recommendedFormat(m) == kOpus128Index, "Large room stays on Opus 128 to protect upload bandwidth");

    m.activePeerCount = 2;
    m.currentFormatIndex = kPcm16Index;
    m.dropRatePerSec = 1.0f;
    check(recommendedFormat(m) == kOpus128Index, "Packet loss immediately drops PCM back to Opus 128");

    m.currentFormatIndex = kOpus128Index;
    m.dropRatePerSec = 4.0f;
    m.secondsSinceFormatChange = 5.0;
    check(recommendedFormat(m) == kOpus96Index, "Sustained heavy loss steps down to safe Opus 96");

    m.currentFormatIndex = kOpus96Index;
    m.dropRatePerSec = 0.0f;
    m.secondsSinceLastDrop = 20.0;
    m.secondsSinceFormatChange = 12.0;
    check(recommendedFormat(m) == kOpus128Index, "Recovers from Opus 96 back to Opus 128 when stable");

    m.automaticEnabled = false;
    m.currentFormatIndex = kOpus96Index;
    check(recommendedFormat(m) == kOpus96Index, "Respects manual codec override");

    // Chat mode / allowPcmUpgrade=false: never stay on or upgrade to PCM.
    Metrics chat;
    chat.currentFormatIndex = kOpus128Index;
    chat.activePeerCount = 2;
    chat.secondsSinceLastDrop = 15.0;
    chat.secondsSinceFormatChange = 15.0;
    chat.dropRatePerSec = 0.0f;
    chat.rttMs = 12.0f;
    chat.rttStdDevMs = 1.5f;
    chat.allowPcmUpgrade = false;
    check(recommendedFormat(chat) == kOpus128Index, "allowPcmUpgrade=false blocks clean-link PCM upgrade");

    chat.currentFormatIndex = kPcm16Index;
    check(recommendedFormat(chat) == kOpus128Index, "allowPcmUpgrade=false downgrades PCM 16 to Opus 128");

    chat.currentFormatIndex = kOpus128Index;
    chat.dropRatePerSec = 4.0f;
    chat.secondsSinceFormatChange = 5.0;
    check(recommendedFormat(chat) == kOpus96Index, "allowPcmUpgrade=false still allows Opus 96 loss fallback");

    chat.currentFormatIndex = kOpus96Index;
    chat.dropRatePerSec = 0.0f;
    chat.secondsSinceLastDrop = 20.0;
    chat.secondsSinceFormatChange = 12.0;
    check(recommendedFormat(chat) == kOpus128Index, "allowPcmUpgrade=false recovers Opus 96 to Opus 128");

    // Chat vs Music (LowLatency) Opus DRED / Deep PLC configuration flags.
    const auto chatProfile = RoomSessionMode::profileFor(RoomSessionMode::Mode::Chat);
    const auto musicProfile = RoomSessionMode::profileFor(RoomSessionMode::Mode::LowLatency);
    check(chatProfile.opusDredEnabled, "Chat enables Opus DRED/Deep PLC flags");
    check(chatProfile.opusDredDuration > 0 && chatProfile.opusDredDuration <= 104,
          "Chat DRED duration is within Opus DRED frame range");
    check(chatProfile.opusDecoderComplexity >= 5,
          "Chat decoder complexity enables Opus Deep PLC");
    check(chatProfile.opusPacketLossPerc > 0 && chatProfile.opusInbandFec == 1,
          "Chat configures loss hint and in-band FEC");
    check(!musicProfile.opusDredEnabled, "Music mode disables Opus DRED");
    check(musicProfile.opusDredDuration == 0 && musicProfile.opusPacketLossPerc == 0 &&
          musicProfile.opusInbandFec == 0 && musicProfile.opusDecoderComplexity == 0,
          "Music mode keeps speech recovery flags off");
    check(musicProfile.opusApplicationType == 0 && musicProfile.opusMinPreferredBlockSize == 0,
          "Music mode stays on the low-latency Opus path");

    return ok ? 0 : 1;
}
