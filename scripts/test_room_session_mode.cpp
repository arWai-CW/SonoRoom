#include "../Source/RoomSessionMode.h"
#include "../Source/RoomJitterTuning.h"
#include "../Source/RoomCodecPolicy.h"
#include <cmath>
#include <iostream>

namespace
{
    bool nearlyEqual(float a, float b, float epsilon = 1e-4f)
    {
        return std::fabs(a - b) <= epsilon;
    }
}

int main()
{
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };

    using namespace RoomSessionMode;

    // --- Mode parsing and defaults ---
    check(modeFromInt(0) == Mode::LowLatency, "0 maps to LowLatency");
    check(modeFromInt(1) == Mode::Chat, "1 maps to Chat");
    check(modeFromInt(-1) == Mode::LowLatency, "Negative values clamp to LowLatency");
    check(modeFromInt(2) == Mode::LowLatency, "Out-of-range values default to LowLatency");
    check(modeFromInt(100) == Mode::LowLatency, "Large out-of-range values default to LowLatency");
    check(Profile().mode == Mode::LowLatency, "Default profile is LowLatency");

    // --- LowLatency profile values ---
    const Profile ll = profileFor(Mode::LowLatency);
    check(ll.mode == Mode::LowLatency, "LowLatency profile mode");
    check(ll.jitterBaselineMs == 0.0f, "LowLatency jitter baseline is 0 (hardware minimum)");
    check(ll.jitterMaxAutoMs == 120.0f, "LowLatency jitter max auto is 120 ms");
    check(ll.jitterFloorMaxAllowanceMs == 60.0f, "LowLatency jitter allowance cap is 60 ms");
    check(ll.enablePlayoutReserveDrain, "LowLatency enables playout reserve drain");
    check(ll.enableAutoProbeDown, "LowLatency enables auto probe down");
    check(ll.resendIntervalMs == 10, "LowLatency resend interval is 10 ms");
    check(ll.resendLimit == 5, "LowLatency resend limit is 5");
    check(ll.resendMaxNumFrames == 16, "LowLatency resend max frames is 16");
    check(ll.resendBufferSizeMs == 1000, "LowLatency resend buffer is 1000 ms");
    check(ll.opusMinPreferredBlockSize == 0, "LowLatency leaves Opus blocksize at format default");
    check(ll.opusApplicationType == 0, "LowLatency uses restricted low-delay Opus");
    check(!ll.opusDredEnabled, "LowLatency keeps Opus DRED/Deep PLC disabled");
    check(ll.opusDredDuration == 0, "LowLatency DRED duration is 0");
    check(ll.opusPacketLossPerc == 0, "LowLatency packet loss hint is 0");
    check(ll.opusInbandFec == 0, "LowLatency in-band FEC is off");
    check(ll.opusDecoderComplexity == 0, "LowLatency decoder complexity stays default (Deep PLC off)");
    check(ll.allowPcmUpgrade, "LowLatency allows PCM upgrade");
    check(ll.preferredChatCodecIndex == 5, "Preferred chat codec index is Opus 128");

    // --- Chat profile values ---
    const Profile chat = profileFor(Mode::Chat);
    check(chat.mode == Mode::Chat, "Chat profile mode");
    check(chat.jitterBaselineMs == 120.0f, "Chat jitter baseline is 120 ms");
    check(chat.jitterMaxAutoMs == 200.0f, "Chat jitter max auto is 200 ms");
    check(chat.jitterFloorMaxAllowanceMs == 100.0f, "Chat jitter allowance cap is 100 ms");
    check(!chat.enablePlayoutReserveDrain, "Chat disables playout reserve drain");
    check(!chat.enableAutoProbeDown, "Chat disables auto probe down");
    check(chat.resendIntervalMs == 25, "Chat resend interval is 25 ms");
    check(chat.resendLimit == 8, "Chat resend limit is 8");
    check(chat.resendMaxNumFrames == 32, "Chat resend max frames is 32");
    check(chat.resendBufferSizeMs == 1000, "Chat resend buffer is 1000 ms");
    check(chat.opusMinPreferredBlockSize == 960, "Chat forces 20 ms Opus frames (960 samples)");
    check(chat.opusApplicationType == 1, "Chat uses OPUS_APPLICATION_AUDIO");
    check(chat.opusDredEnabled, "Chat enables Opus DRED/Deep PLC");
    check(chat.opusDredDuration == 100, "Chat DRED history is 100 x 10 ms frames (1 s)");
    check(chat.opusPacketLossPerc == 10, "Chat encoder packet loss hint is 10 percent");
    check(chat.opusInbandFec == 1, "Chat enables in-band FEC");
    check(chat.opusDecoderComplexity == 10, "Chat decoder complexity is 10 (Deep PLC enabled)");
    check(chat.opusDecoderComplexity >= 5, "Chat decoder complexity meets Opus Deep PLC threshold");
    check(!chat.allowPcmUpgrade, "Chat disallows PCM upgrade");
    check(chat.preferredChatCodecIndex == 5, "Chat prefers Opus 128");

    // --- Jitter tuning integration ---
    using namespace RoomJitterTuning;
    check(nearlyEqual(jitterFloor(6, 1.0e6f, 1.0f, ll.jitterFloorMaxAllowanceMs), 66.0f),
          "LowLatency jitter floor caps allowance at 60 ms");
    check(nearlyEqual(jitterFloor(6, 1.0e6f, 1.0f, chat.jitterFloorMaxAllowanceMs), 106.0f),
          "Chat jitter floor caps allowance at 100 ms");

    float lowLatencyBuffer = 120.0f;
    for (int i = 0; i < 10; ++i)
        lowLatencyBuffer = afterLoss(lowLatencyBuffer, 20.0f, 20.0f, 1.0, 5.0f, 0.5f, ll.jitterMaxAutoMs);
    check(nearlyEqual(lowLatencyBuffer, 120.0f), "LowLatency loss growth caps at 120 ms");

    float chatBuffer = 120.0f;
    for (int i = 0; i < 10; ++i)
        chatBuffer = afterLoss(chatBuffer, 20.0f, 20.0f, 1.0, 5.0f, 0.5f, chat.jitterMaxAutoMs);
    check(nearlyEqual(chatBuffer, 200.0f), "Chat loss growth expands up to 200 ms");
    check(nearlyEqual(afterLoss(120.0f, 20.0f, 20.0f, 1.0, 5.0f, 0.5f, chat.jitterMaxAutoMs), 140.0f),
          "Chat loss growth steps up by one block above the 120 ms baseline");

    check(nearlyEqual(probe(140.0f, 20.0f, 10.0f, 12.0, 99.0, 5.0, chat.enableAutoProbeDown), 140.0f),
          "Chat probe holds the raised buffer steady");
    check(nearlyEqual(probe(140.0f, 20.0f, 10.0f, 12.0, 99.0, 5.0, ll.enableAutoProbeDown), 120.0f),
          "LowLatency probe steps the buffer down when stable");

    // --- Codec policy integration ---
    using namespace RoomCodecPolicy;
    Metrics m;
    m.currentFormatIndex = kOpus128Index;
    m.activePeerCount = 2;
    m.secondsSinceLastDrop = 15.0;
    m.secondsSinceFormatChange = 15.0;
    m.dropRatePerSec = 0.0f;
    m.rttMs = 12.0f;
    m.rttStdDevMs = 1.5f;
    m.allowPcmUpgrade = chat.allowPcmUpgrade;
    check(recommendedFormat(m) == kOpus128Index, "Chat does not upgrade Opus 128 to PCM 16 on clean links");

    m.currentFormatIndex = kPcm16Index;
    check(recommendedFormat(m) == kOpus128Index, "Chat immediately downgrades PCM 16 to Opus 128");

    m.currentFormatIndex = kOpus128Index;
    m.dropRatePerSec = 4.0f;
    m.secondsSinceFormatChange = 5.0;
    check(recommendedFormat(m) == kOpus96Index, "Chat still steps down to Opus 96 under severe loss");

    m.currentFormatIndex = kOpus96Index;
    m.dropRatePerSec = 0.0f;
    m.secondsSinceLastDrop = 20.0;
    m.secondsSinceFormatChange = 12.0;
    check(recommendedFormat(m) == kOpus128Index, "Chat recovers Opus 96 to Opus 128");

    m.currentFormatIndex = kOpus128Index;
    m.secondsSinceLastDrop = 15.0;
    m.secondsSinceFormatChange = 15.0;
    m.allowPcmUpgrade = ll.allowPcmUpgrade;
    check(recommendedFormat(m) == kPcm16Index, "LowLatency still allows the clean-link PCM upgrade");

    return ok ? 0 : 1;
}
