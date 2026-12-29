// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomStreamBridge.h"
#include "../Source/RoomStreamMix.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>

using roomstream::Bridge;

static void require (bool condition, const char* message)
{
    if (! condition)
    {
        std::cerr << message << '\n';
        std::exit (1);
    }
}

static void simulate (int nominalRate, int actualRate, int outputRate,
                      int sourceBlock, int sinkBlock, int duration)
{
    constexpr double tau = 6.28318530717958647692;
    constexpr int tone = 997;
    const bool downsample = nominalRate > outputRate;
    auto bridge = std::make_unique<Bridge>();
    bridge->prepare (nominalRate, outputRate, sourceBlock, sinkBlock);
    std::array<float, 512> inLeft, inRight, outLeft, outRight;
    int sent = 0, played = 0, crossings = 0, firstCrossing = 0, lastCrossing = 0, measured = 0;
    bool started = false;
    float previous = 0.0f;
    double leftPower = 0.0, rightPower = 0.0;
    while (played < duration * outputRate)
    {
        if (static_cast<double> (sent) / actualRate <= static_cast<double> (played) / outputRate)
        {
            for (int i = 0; i < sourceBlock; ++i)
            {
                const auto t = static_cast<double> (sent + i) / actualRate;
                inLeft[i] = static_cast<float> (0.5 * std::sin (tau * tone * t));
                inRight[i] = static_cast<float> (0.25 * std::sin (tau * (downsample ? 36000 : 1820) * t));
            }
            require (bridge->push (inLeft.data(), inRight.data(), sourceBlock), "FIFO overflow");
            sent += sourceBlock;
        }
        else
        {
            const auto result = bridge->render (outLeft.data(), outRight.data(), sinkBlock);
            require (result != Bridge::Result::interrupted, "Output interrupted");
            require (! started || result == Bridge::Result::playing, "Unexpected buffering after startup");
            started = result == Bridge::Result::playing;
            if (played > (duration - 8) * outputRate)
            {
                for (int i = 0; i < sinkBlock; ++i)
                {
                    require (std::isfinite (outLeft[i]) && std::isfinite (outRight[i]), "Non-finite output");
                    leftPower += outLeft[i] * outLeft[i];
                    rightPower += outRight[i] * outRight[i];
                    if (previous < 0.0f && outLeft[i] >= 0.0f)
                    {
                        if (crossings++ == 0)
                            firstCrossing = played + i;
                        lastCrossing = played + i;
                    }
                    previous = outLeft[i];
                    ++measured;
                }
            }
            played += sinkBlock;
        }
    }

    require (crossings > 0, "No output signal");
    const auto frequency = (crossings - 1.0) * outputRate / (lastCrossing - firstCrossing);
    const auto leftRms = std::sqrt (leftPower / measured);
    const auto rightRms = std::sqrt (rightPower / measured);
    require (std::abs (leftRms - std::sqrt (0.125)) < 0.0005, "Passband gain changed");
    require (downsample ? rightRms < 0.000025 : std::abs (rightRms - std::sqrt (0.03125)) < 0.0005,
             "Alias leaked or stereo channel was altered");
    std::cout << nominalRate << " (actual " << actualRate << ") -> " << outputRate
              << " Hz: no interruptions; " << frequency << " Hz test tone; right RMS " << rightRms << '\n';
    require (std::abs (frequency - tone) < 0.05, "Residual pitch error after clock lock");
}

int main()
{
    roomstream::FreshMix mix;
    require(!mix.take(128), "No stream mix before processing");
    mix.publish(128);
    require(mix.take(128), "A fresh stream mix is available");
    require(!mix.take(128), "A stream mix is consumed once");
    mix.publish(128);
    mix.reset();
    require(!mix.take(128), "A skipped callback or resize cannot replay the previous stream mix");
    mix.publish(128);
    require(!mix.take(256) && !mix.take(128), "A mismatched block is discarded");
    require(!mix.take(0), "An empty block has no stream mix");

    for (const bool muted : { false, true }) {
        for (const bool audition : { false, true }) {
            float stream = 0.25f;
            float monitor = 0.5f;
            roomstream::routeSelf(muted, audition, [&] { stream += 0.125f; }, [&] { monitor += 0.125f; });
            require(stream == (muted ? 0.25f : 0.375f), "Stream voice is added once unless muted");
            require(monitor == (!muted && audition ? 0.625f : 0.5f), "Audition only changes the monitor");
        }
    }

    for (const bool useSentCopy : { false, true }) {
        float monoMonitor = 0.25f;
        std::array<float, 2> stream {};
        roomstream::captureWithMonitor(useSentCopy, [&] {
            stream.fill(monoMonitor);
        }, [&] {
            monoMonitor += 0.125f;
        });
        if (useSentCopy)
            for (auto& channel : stream)
                channel += 0.125f;
        require(monoMonitor == 0.375f, "The local monitor retains its metronome");
        require(stream[0] == 0.375f && stream[1] == 0.375f, "Mono monitoring adds one metronome per stream channel");
    }

    simulate (48000, 48010, 48000, 127, 256, 30);
    simulate (44100, 44055, 48000, 257, 192, 45);
    simulate (144000, 144000, 48000, 512, 384, 32);

    // Invalid / non-finite / zero / negative sample rates must not crash or OOB.
    {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const struct { double src, dst; int sb, db; } cases[] = {
            {0.0, 48000.0, 256, 256},
            {48000.0, 0.0, 256, 256},
            {-48000.0, 48000.0, 256, 256},
            {48000.0, -48000.0, 256, 256},
            {nan, 48000.0, 256, 256},
            {48000.0, nan, 256, 256},
            {inf, 48000.0, 256, 256},
            {48000.0, inf, 256, 256},
            {1e300, 1.0, 512, 512},
            {1.0, 1e300, 512, 512},
            {1e-300, 48000.0, 256, 256},
            {48000.0, 1e-300, 256, 256},
            {48000.0, 48000.0, -64, -64},
            // Extreme ratio + huge block sizes must not deadlock in Result::buffering.
            {1920000.0, 8000.0, 65536, 65536},
        };

        std::array<float, 256> inL {}, inR {}, outL {}, outR {};
        inL.fill (0.25f);
        inR.fill (-0.25f);

        for (const auto& c : cases)
        {
            auto bridge = std::make_unique<Bridge>();
            bridge->prepare (c.src, c.dst, c.sb, c.db);
            // Fill buffer up to capacity and ensure render exits buffering cleanly.
            bool leftBuffering = false;
            for (int iter = 0; iter < 512; ++iter)
            {
                bridge->push (inL.data(), inR.data(), static_cast<int> (inL.size()));
                const auto res = bridge->render (outL.data(), outR.data(), static_cast<int> (outL.size()));
                for (int i = 0; i < static_cast<int> (outL.size()); ++i)
                    require (std::isfinite (outL[i]) && std::isfinite (outR[i]), "Non-finite output on invalid rate case");
                if (res != Bridge::Result::buffering)
                {
                    leftBuffering = true;
                    break;
                }
            }
            require (leftBuffering, "Bridge stuck permanently in buffering");
        }
    }
    std::cout << "test_room_stream_bridge PASSED\n";
}
