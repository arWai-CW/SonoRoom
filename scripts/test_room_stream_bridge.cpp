// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomStreamBridge.h"

#include <cstdlib>
#include <iostream>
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
    simulate (48000, 48010, 48000, 127, 256, 30);
    simulate (44100, 44055, 48000, 257, 192, 45);
    simulate (144000, 144000, 48000, 512, 384, 32);
}
