// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Property-Based Tests for P0 Audio / DSP / Playout / Capacity / StreamMix headers.
// Zero JUCE dependencies.

#include "room_pbt.h"

#include "../Source/RoomAudioBufferCapacity.h"
#include "../Source/RoomJitterTuning.h"
#include "../Source/RoomMixerPan.h"
#include "../Source/RoomSafetyGuard.h"
#include "../Source/RoomStreamBridge.h"
#include "../Source/RoomStreamMix.h"
#include "../deps/aoo/lib/src/sonoroom_playout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace
{

struct MockAudioBuffer {
    int channels = 0;
    int samples = 0;
    int getNumChannels() const noexcept { return channels; }
    int getNumSamples() const noexcept { return samples; }
};

float runSoftLimiterSingle(float x, float thrDb, float ceilDb) noexcept
{
    RoomSafetyGuard::SoftLimiter limiter;
    float sample = x;
    float* chs[1] = {&sample};
    RoomSafetyGuard::SoftLimiterParams params;
    params.enabled = true;
    params.thresholdDb = thrDb;
    params.ceilingDb = ceilDb;
    limiter.processBlock(chs, 1, 1, params);
    return sample;
}

bool sameSignBit(float a, float b) noexcept
{
    return std::signbit(a) == std::signbit(b);
}

std::string formatFloat(float v)
{
    std::ostringstream oss;
    oss << v;
    return oss.str();
}

} // namespace

int main(int argc, char* argv[])
{
    const auto cfg = roompbt::parseConfig(argc, argv, 400);
    roompbt::Runner runner(cfg);

    // 1. RoomSafetyGuard::SoftLimiter — finiteness, ceiling, odd symmetry, passthrough
    runner.forAll("SoftLimiter.finite_ceiling_symmetry_passthrough",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      const float x = rng.genAdversarialFloat();
                      const float thrDb = rng.genAdversarialFloat();
                      const float ceilDb = rng.genAdversarialFloat();

                      const auto clamped = RoomSafetyGuard::SoftLimiter::clampParams({true, thrDb, ceilDb});
                      const float thrLin = std::pow(10.0f, clamped.thresholdDb / 20.0f);
                      const float ceilLin = std::pow(10.0f, clamped.ceilingDb / 20.0f);

                      const float yPos = runSoftLimiterSingle(x, thrDb, ceilDb);
                      if (!std::isfinite(yPos)) {
                          detail = "non-finite output for x=" + formatFloat(x) + " thrDb=" + formatFloat(thrDb) +
                                   " ceilDb=" + formatFloat(ceilDb);
                          return false;
                      }
                      if (std::fabs(yPos) > ceilLin + 1e-4f) {
                          detail = "ceiling violated: |y|=" + formatFloat(std::fabs(yPos)) +
                                   " > ceilLin=" + formatFloat(ceilLin) + " (x=" + formatFloat(x) + ")";
                          return false;
                      }

                      // Odd symmetry: f(-x) == -f(x) (for finite inputs; non-finite maps to +0.0f).
                      if (std::isfinite(x)) {
                          const float yNeg = runSoftLimiterSingle(-x, thrDb, ceilDb);
                          if (yNeg != -yPos || !sameSignBit(yNeg, -yPos)) {
                              detail = "odd symmetry violated: f(" + formatFloat(x) + ")=" + formatFloat(yPos) +
                                       ", f(" + formatFloat(-x) + ")=" + formatFloat(yNeg);
                              return false;
                          }
                          if (std::fabs(x) <= thrLin) {
                              if (yPos != x || !sameSignBit(yPos, x)) {
                                  detail = "passthrough violated: x=" + formatFloat(x) +
                                           " thrLin=" + formatFloat(thrLin) + " y=" + formatFloat(yPos);
                                  return false;
                              }
                          }
                      }
                      return true;
                  });

    // 2. RoomSafetyGuard::SoftLimiter — monotonicity on finite inputs
    runner.forAll("SoftLimiter.monotonic_finite", [](roompbt::Rng& rng, size_t, std::string& detail) {
        float x1 = rng.genFiniteFloat();
        float x2 = rng.genFiniteFloat();
        if (x1 > x2)
            std::swap(x1, x2);
        const float thrDb = rng.genAdversarialFloat();
        const float ceilDb = rng.genAdversarialFloat();

        const float y1 = runSoftLimiterSingle(x1, thrDb, ceilDb);
        const float y2 = runSoftLimiterSingle(x2, thrDb, ceilDb);
        if (!std::isfinite(y1) || !std::isfinite(y2) || y1 > y2) {
            detail = "monotonicity violated: x1=" + formatFloat(x1) + " -> y1=" + formatFloat(y1) +
                     ", x2=" + formatFloat(x2) + " -> y2=" + formatFloat(y2);
            return false;
        }
        return true;
    });

    // 3. RoomSafetyGuard::sanitizeBlock — finiteness, ceiling, odd symmetry, passthrough, monotonicity
    runner.forAll("sanitizeBlock.contract", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const int numChannels = rng.genInt(1, 4);
        const int numSamples = rng.genInt(1, 64);
        std::vector<std::vector<float>> storage(static_cast<size_t>(numChannels),
                                                std::vector<float>(static_cast<size_t>(numSamples)));
        std::vector<std::vector<float>> orig(static_cast<size_t>(numChannels),
                                             std::vector<float>(static_cast<size_t>(numSamples)));
        std::vector<float*> ptrs(static_cast<size_t>(numChannels));
        for (int ch = 0; ch < numChannels; ++ch) {
            for (int i = 0; i < numSamples; ++i) {
                const float v = rng.genAdversarialFloat();
                storage[static_cast<size_t>(ch)][static_cast<size_t>(i)] = v;
                orig[static_cast<size_t>(ch)][static_cast<size_t>(i)] = v;
            }
            ptrs[static_cast<size_t>(ch)] = storage[static_cast<size_t>(ch)].data();
        }

        const auto stats = RoomSafetyGuard::sanitizeBlock(ptrs.data(), numChannels, numSamples);
        uint64_t expectedNonFinite = 0;
        for (int ch = 0; ch < numChannels; ++ch) {
            for (int i = 0; i < numSamples; ++i) {
                const float x = orig[static_cast<size_t>(ch)][static_cast<size_t>(i)];
                const float y = storage[static_cast<size_t>(ch)][static_cast<size_t>(i)];
                if (!std::isfinite(y)) {
                    detail = "sanitizeBlock produced non-finite output for x=" + formatFloat(x);
                    return false;
                }
                if (std::fabs(y) > RoomSafetyGuard::kSoftCeiling + 1e-4f) {
                    detail = "sanitizeBlock exceeded ceiling: |y|=" + formatFloat(std::fabs(y));
                    return false;
                }
                if (!std::isfinite(x)) {
                    ++expectedNonFinite;
                    if (y != 0.0f) {
                        detail = "non-finite input did not become 0.0f";
                        return false;
                    }
                } else {
                    const float yNeg = RoomSafetyGuard::sanitizeSample(-x);
                    if (yNeg != -y) {
                        detail = "sanitizeSample odd symmetry violated for x=" + formatFloat(x);
                        return false;
                    }
                    if (std::fabs(x) <= RoomSafetyGuard::kLinearThreshold && y != x) {
                        detail = "sanitizeSample passthrough violated for x=" + formatFloat(x);
                        return false;
                    }
                }
            }
        }
        if (stats.nonFiniteSamples != expectedNonFinite) {
            detail = "nonFiniteSamples mismatch: got " + std::to_string(stats.nonFiniteSamples) + ", expected " +
                     std::to_string(expectedNonFinite);
            return false;
        }

        // Pairwise monotonicity on finite inputs.
        float a = rng.genFiniteFloat();
        float b = rng.genFiniteFloat();
        if (a > b)
            std::swap(a, b);
        if (RoomSafetyGuard::sanitizeSample(a) > RoomSafetyGuard::sanitizeSample(b)) {
            detail = "sanitizeSample monotonicity violated: a=" + formatFloat(a) + " b=" + formatFloat(b);
            return false;
        }
        return true;
    });

    // 4. RoomMixerPan — clamped bounds, participant pan target, stereo pair width preservation
    runner.forAll("RoomMixerPan.bounds_target_width", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const int numGroups = rng.genInt(1, 8);
        std::vector<std::vector<float>> channels(static_cast<size_t>(numGroups));
        std::vector<float> origHalfWidth(static_cast<size_t>(numGroups), 0.0f);
        for (int g = 0; g < numGroups; ++g) {
            const int chCount = rng.genInt(1, 2);
            channels[static_cast<size_t>(g)].resize(static_cast<size_t>(chCount), 0.0f);
            if (chCount == 2) {
                const float hw = rng.genFloat(-1.0f, 1.0f);
                origHalfWidth[static_cast<size_t>(g)] = hw;
                channels[static_cast<size_t>(g)][0] = -hw;
                channels[static_cast<size_t>(g)][1] = hw;
            }
        }

        const float rawPan = rng.genFloat(-2.5f, 2.5f);
        const float expectedPan = std::clamp(rawPan, -1.0f, 1.0f);

        roommixer::setParticipantPan(
            rawPan, numGroups,
            [&](int g) { return static_cast<int>(channels[static_cast<size_t>(g)].size()); },
            [&](int g) {
                return (channels[static_cast<size_t>(g)][1] - channels[static_cast<size_t>(g)][0]) * 0.5f;
            },
            [&](int g, int ch, float v) {
                channels[static_cast<size_t>(g)][static_cast<size_t>(ch)] = v;
            });

        const float availableHalfWidth = std::min(1.0f + expectedPan, 1.0f - expectedPan);
        for (int g = 0; g < numGroups; ++g) {
            const auto& group = channels[static_cast<size_t>(g)];
            for (float v : group) {
                if (!std::isfinite(v) || v < -1.0f - 1e-6f || v > 1.0f + 1e-6f) {
                    detail = "channel pan out of [-1, 1]: " + formatFloat(v);
                    return false;
                }
            }
            if (group.size() == 2) {
                const float newHalfWidth = (group[1] - group[0]) * 0.5f;
                const float origHw = origHalfWidth[static_cast<size_t>(g)];
                if (std::fabs(origHw) <= availableHalfWidth) {
                    if (std::fabs(newHalfWidth - origHw) > 1e-5f) {
                        detail = "unclipped stereo width not preserved: orig=" + formatFloat(origHw) +
                                 " new=" + formatFloat(newHalfWidth) + " pan=" + formatFloat(expectedPan);
                        return false;
                    }
                }
            }
        }

        const float gotPan = roommixer::getParticipantPan(
            numGroups,
            [&](int g) { return static_cast<int>(channels[static_cast<size_t>(g)].size()); },
            [&](int g, int ch) { return channels[static_cast<size_t>(g)][static_cast<size_t>(ch)]; });
        if (std::fabs(gotPan - expectedPan) > 1e-5f) {
            detail = "participant pan mismatch: got=" + formatFloat(gotPan) +
                     " expected=" + formatFloat(expectedPan);
            return false;
        }
        return true;
    });

    // 5. RoomJitterTuning — jitterFloor finiteness & bounds; afterLoss with zero loss never increases
    runner.forAll("RoomJitterTuning.floor_and_zero_loss", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const float minMs = rng.genFloat(0.0f, 200.0f);
        const float var = rng.genAdversarialFloat();
        const float fill = rng.genAdversarialFloat();
        const float maxAllow = rng.genFloat(0.0f, 120.0f);

        const float floorMs = RoomJitterTuning::jitterFloor(minMs, var, fill, maxAllow);
        if (!std::isfinite(floorMs)) {
            detail = "jitterFloor non-finite: minMs=" + formatFloat(minMs) + " var=" + formatFloat(var) +
                     " fill=" + formatFloat(fill);
            return false;
        }
        if (floorMs < minMs - 1e-4f || floorMs > minMs + maxAllow + 4.0f + 1e-4f) {
            detail = "jitterFloor out of bounds: got=" + formatFloat(floorMs) + " min=" + formatFloat(minMs) +
                     " max=" + formatFloat(minMs + maxAllow + 4.0f);
            return false;
        }

        // Zero loss (dropsPerSecond == 0.0f <= threshold) must never increase currentMs.
        const float currentMs = rng.genFloat(0.0f, 250.0f);
        const float blockMs = rng.genFloat(0.5f, 40.0f);
        const double secSinceAdj = rng.genDouble(0.0, 60.0);
        const float threshold = rng.genFloat(0.0f, 5.0f);
        const float maxAuto = rng.genFloat(20.0f, 240.0f);
        const float after = RoomJitterTuning::afterLoss(currentMs, blockMs, floorMs, secSinceAdj, 0.0f, threshold,
                                                        maxAuto);
        if (after > currentMs) {
            detail = "afterLoss increased jitter on zero loss: current=" + formatFloat(currentMs) +
                     " after=" + formatFloat(after);
            return false;
        }
        return true;
    });

    // 6. sonoroom_playout — packets_retained_on_shrink & splice_covers_callback
    runner.forAll("sonoroom_playout.shrink_and_splice", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const int32_t queued = rng.genInt<int32_t>(0, 10000);
        const int32_t cap = rng.genInt<int32_t>(1, 10000);
        const int32_t retained = sonoroom_playout::packets_retained_on_shrink(queued, cap);
        const int32_t upper = std::min(queued, cap - 1);
        if (retained < 0 || retained > upper) {
            detail = "packets_retained_on_shrink out of bounds: retained=" + std::to_string(retained) +
                     " queued=" + std::to_string(queued) + " cap=" + std::to_string(cap);
            return false;
        }

        const int32_t contiguous = rng.genInt<int32_t>(0, 8);
        const double inputFrames = rng.genDouble(0.0, 4096.0);
        const int32_t packetFrames = rng.genInt<int32_t>(16, 2048);
        static constexpr int32_t kRates[] = {8000, 16000, 24000, 32000, 44100, 48000, 88200, 96000};
        const int32_t packetRate = kRates[rng.nextU64() % 8];
        const int32_t callbackFrames = rng.genInt<int32_t>(16, 2048);
        const int32_t callbackRate = kRates[rng.nextU64() % 8];

        const bool got = sonoroom_playout::splice_covers_callback(contiguous, inputFrames, packetFrames, packetRate,
                                                                  callbackFrames, callbackRate);
        const double fastestSrc = packetRate * sonoroom_playout::max_resampler_rate_factor;
        const double slowestSink = callbackRate * sonoroom_playout::min_resampler_rate_factor;
        const bool expected = (contiguous >= 2) &&
                              ((inputFrames + packetFrames) * (slowestSink / fastestSrc) >= callbackFrames);
        if (got != expected) {
            detail = "splice_covers_callback contract mismatch";
            return false;
        }
        return true;
    });

    // 7. RoomAudioBufferCapacity — exact biconditional invariant across edge/zero/negative/large dims
    runner.forAll("RoomAudioBufferCapacity.biconditional", [](roompbt::Rng& rng, size_t, std::string& detail) {
        auto pickDim = [](roompbt::Rng& r) -> int {
            const uint32_t b = r.nextU32() % 10;
            if (b == 0)
                return 0;
            if (b == 1)
                return -1;
            if (b == 2)
                return r.genInt(-1000, 0);
            if (b == 3)
                return std::numeric_limits<int>::max();
            if (b == 4)
                return std::numeric_limits<int>::min();
            return r.genInt(1, 8192);
        };
        const int bufCh = pickDim(rng);
        const int bufN = pickDim(rng);
        const int reqCh = pickDim(rng);
        const int reqN = pickDim(rng);

        MockAudioBuffer buf{bufCh, bufN};
        const bool fitsVal = roomaudio::fits(buf, reqCh, reqN);
        const bool resizeVal = roomaudio::needsSharedReverbResize(bufCh, bufN, reqCh, reqN);
        if (fitsVal == resizeVal) {
            detail = "fits and needsSharedReverbResize must be logical negations: buf=(" + std::to_string(bufCh) +
                     "," + std::to_string(bufN) + ") req=(" + std::to_string(reqCh) + "," + std::to_string(reqN) +
                     ")";
            return false;
        }
        const bool expectedFits = (reqCh <= bufCh) && (reqN <= bufN);
        if (fitsVal != expectedFits) {
            detail = "fits mismatch";
            return false;
        }
        return true;
    });

    // 8. RoomStreamMix::FreshMix — stateful model-based PBT
    runner.forAll("RoomStreamMix.FreshMix_model", [](roompbt::Rng& rng, size_t, std::string& detail) {
        roomstream::FreshMix mix;
        int modelPublished = 0;

        const size_t steps = rng.genInt<size_t>(1, 100);
        for (size_t s = 0; s < steps; ++s) {
            const int op = rng.genInt(0, 2);
            if (op == 0) {
                const int count = rng.genInt(-4, 16);
                mix.publish(count);
                modelPublished = count;
            } else if (op == 1) {
                const int count = rng.genInt(-4, 16);
                const bool actual = mix.take(count);
                const bool expected = (count > 0) && (modelPublished == count);
                modelPublished = 0;
                if (actual != expected) {
                    detail = "step=" + std::to_string(s) + " take(" + std::to_string(count) +
                             ") got=" + std::to_string(actual) + " expected=" + std::to_string(expected);
                    return false;
                }
            } else {
                mix.reset();
                modelPublished = 0;
            }
        }
        return true;
    });

    // 9. RoomStreamBridge — adversarial rates never crash or emit non-finite; valid rates escape buffering
    runner.forAll("RoomStreamBridge.rates_and_escape_buffering",
                  [](roompbt::Rng& rng, size_t iter, std::string& detail) {
                      auto bridge = std::make_unique<roomstream::Bridge>();

                      auto pickRate = [](roompbt::Rng& r) -> double {
                          const uint32_t b = r.nextU32() % 12;
                          switch (b) {
                          case 0:
                              return 0.0;
                          case 1:
                              return -48000.0;
                          case 2:
                              return std::numeric_limits<double>::quiet_NaN();
                          case 3:
                              return std::numeric_limits<double>::infinity();
                          case 4:
                              return -std::numeric_limits<double>::infinity();
                          case 5:
                              return 1e-12;
                          case 6:
                              return 1e12;
                          case 7:
                              return 8000.0;
                          case 8:
                              return 44100.0;
                          case 9:
                              return 48000.0;
                          case 10:
                              return 96000.0;
                          default:
                              return r.genDouble(100.0, 384000.0);
                          }
                      };

                      const double srcRate = pickRate(rng);
                      const double outRate = pickRate(rng);
                      const int srcBlock = rng.genInt(-16, 1024);
                      const int outBlock = rng.genInt(-16, 1024);
                      bridge->prepare(srcRate, outRate, srcBlock, outBlock);

                      std::array<float, 256> inL{};
                      std::array<float, 256> inR{};
                      for (size_t i = 0; i < inL.size(); ++i) {
                          inL[i] = rng.genFloat(-1.0f, 1.0f);
                          inR[i] = rng.genFloat(-1.0f, 1.0f);
                      }
                      std::array<float, 128> outL{};
                      std::array<float, 128> outR{};

                      for (int b = 0; b < 4; ++b)
                          bridge->push(inL.data(), inR.data(), 256);

                      for (int b = 0; b < 4; ++b) {
                          (void)bridge->render(outL.data(), outR.data(), 128);
                          for (size_t i = 0; i < outL.size(); ++i) {
                              if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) {
                                  detail = "non-finite output from Bridge::render for srcRate=" +
                                           std::to_string(srcRate) + " outRate=" + std::to_string(outRate);
                                  return false;
                              }
                          }
                      }

                      // Every 5th iteration also verify valid streaming escapes Result::buffering.
                      if (iter % 5 == 0) {
                          static constexpr double kValidRates[] = {44100.0, 48000.0, 96000.0};
                          const double sr = kValidRates[rng.nextU64() % 3];
                          const double oor = kValidRates[rng.nextU64() % 3];
                          bridge->prepare(sr, oor, 128, 128);
                          bool escaped = false;
                          for (int step = 0; step < 64; ++step) {
                              bridge->push(inL.data(), inR.data(), 256);
                              const auto res = bridge->render(outL.data(), outR.data(), 128);
                              for (size_t i = 0; i < outL.size(); ++i) {
                                  if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) {
                                      detail = "non-finite output during valid streaming";
                                      return false;
                                  }
                              }
                              if (res != roomstream::Bridge::Result::buffering) {
                                  escaped = true;
                                  break;
                              }
                          }
                          if (!escaped) {
                              detail = "Bridge never escaped Result::buffering for sr=" + std::to_string(sr) +
                                       " outRate=" + std::to_string(oor);
                              return false;
                          }
                      }
                      return true;
                  },
                  300);

    return runner.finish("test_room_pbt_audio");
}
