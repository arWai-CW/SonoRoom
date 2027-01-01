#include "../Source/Metronome.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
juce::MemoryBlock makeImpulseWav(float amplitude, double sampleRate)
{
    juce::MemoryBlock block;
    juce::WavAudioFormat wav;
    auto stream = std::make_unique<juce::MemoryOutputStream>(block, false);
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wav.createWriterFor(stream.release(), sampleRate, 1, 16, {}, 0));
    if (!writer)
        return block;

    juce::AudioBuffer<float> buf(1, 16);
    buf.clear();
    buf.setSample(0, 0, amplitude);
    writer->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
    writer.reset();
    return block;
}

struct ClickEvent
{
    int sampleIndex = 0;
    bool isBar = false;
};

std::vector<ClickEvent> collectClicks(SonoAudio::Metronome& met,
                                      int totalSamples,
                                      int blockSize,
                                      double sampleRate,
                                      double bpm,
                                      bool relativeTime)
{
    std::vector<ClickEvent> clicks;
    std::vector<float> bufL((size_t) blockSize, 0.0f);
    std::vector<float> bufR((size_t) blockSize, 0.0f);
    int lastClickSample = -100;

    for (int pos = 0; pos < totalSamples; pos += blockSize) {
        const int n = std::min(blockSize, totalSamples - pos);
        std::fill(bufL.begin(), bufL.begin() + n, 0.0f);
        std::fill(bufR.begin(), bufR.begin() + n, 0.0f);
        const double ppq = (pos / sampleRate) * (bpm / 60.0);
        met.processMix(n, bufL.data(), bufR.data(), ppq, relativeTime);
        for (int i = 0; i < n; ++i) {
            const int globalSample = pos + i;
            if (bufL[(size_t) i] > 0.15f && (globalSample - lastClickSample) > 8) {
                clicks.push_back({ globalSample, bufL[(size_t) i] > 0.55f });
                lastClickSample = globalSample;
            }
        }
    }
    return clicks;
}

bool check(bool condition, const char* label)
{
    if (!condition)
        std::cerr << "FAIL: " << label << '\n';
    return condition;
}
} // namespace

int main()
{
    constexpr double sampleRate = 48000.0;
    constexpr double bpm = 120.0; // 24000 samples per quarter note, 12000 per eighth note
    constexpr int blockSize = 256;

    const auto barWav = makeImpulseWav(0.8f, sampleRate);
    const auto beatWav = makeImpulseWav(0.3f, sampleRate);

    bool ok = true;
    ok &= check(barWav.getSize() > 44 && beatWav.getSize() > 44, "wav fixtures created");

    auto makeMet = [&](int presetIndex) {
        auto met = std::make_unique<SonoAudio::Metronome>(sampleRate);
        met->loadBarSoundFromBinaryData(barWav.getData(), barWav.getSize());
        met->loadBeatSoundFromBinaryData(beatWav.getData(), beatWav.getSize());
        met->setTempo(bpm);
        const auto& ts = SonoAudio::Metronome::getTimeSignaturePreset(presetIndex);
        met->setTimeSignature(ts.beatsPerBar, ts.beatUnit);
        met->setGain(1.0f, true);
        met->resetRelativeStart();
        return met;
    };

    // 1. Off (preset 0: 1/4, no accent)
    {
        auto met = makeMet(0);
        auto clicks = collectClicks(*met, 90000, blockSize, sampleRate, bpm, true);
        ok &= check(clicks.size() == 4, "Off: 4 clicks in 90000 samples");
        for (size_t i = 0; i < clicks.size(); ++i) {
            ok &= check(!clicks[i].isBar, "Off: never plays bar accent");
            ok &= check(std::abs(clicks[i].sampleIndex - (int) (i * 24000)) <= 2, "Off: quarter-note spacing");
        }
    }

    // 2. 3/4 (preset 2: 3 beats per bar, quarter-note unit)
    {
        auto met = makeMet(2);
        auto clicks = collectClicks(*met, 140000, blockSize, sampleRate, bpm, true);
        ok &= check(clicks.size() == 6, "3/4: 6 clicks in 2 bars");
        for (size_t i = 0; i < clicks.size(); ++i) {
            const bool expectBar = (i % 3 == 0);
            ok &= check(clicks[i].isBar == expectBar, "3/4: accent on beat 1 of every 3");
            ok &= check(std::abs(clicks[i].sampleIndex - (int) (i * 24000)) <= 2, "3/4: quarter-note spacing");
        }
    }

    // 3. 4/4 (preset 3: 4 beats per bar, quarter-note unit)
    {
        auto met = makeMet(3);
        auto clicks = collectClicks(*met, 110000, blockSize, sampleRate, bpm, true);
        ok &= check(clicks.size() == 5, "4/4: 5 clicks");
        for (size_t i = 0; i < clicks.size(); ++i) {
            const bool expectBar = (i % 4 == 0);
            ok &= check(clicks[i].isBar == expectBar, "4/4: accent on beat 1 of every 4");
        }
    }

    // 4. 6/8 (preset 5: 6 beats per bar, eighth-note unit = 2x quarter-note BPM)
    {
        auto met = makeMet(5);
        auto clicks = collectClicks(*met, 80000, blockSize, sampleRate, bpm, true);
        ok &= check(clicks.size() == 7, "6/8: 7 eighth-note clicks in 80000 samples");
        for (size_t i = 0; i < clicks.size(); ++i) {
            const bool expectBar = (i % 6 == 0);
            ok &= check(clicks[i].isBar == expectBar, "6/8: accent on beat 1 of every 6");
            ok &= check(std::abs(clicks[i].sampleIndex - (int) (i * 12000)) <= 2, "6/8: eighth-note spacing");
        }
    }

    // 5. Host sync (relativeTime = false) in 6/8 using quarter-note ppqPosition
    {
        auto met = makeMet(5);
        auto clicks = collectClicks(*met, 80000, blockSize, sampleRate, bpm, false);
        ok &= check(clicks.size() == 7, "6/8 host sync: 7 eighth-note clicks");
        for (size_t i = 0; i < clicks.size(); ++i) {
            const bool expectBar = (i % 6 == 0);
            ok &= check(clicks[i].isBar == expectBar, "6/8 host sync: accent on beat 1 of every 6");
            ok &= check(std::abs(clicks[i].sampleIndex - (int) (i * 12000)) <= 2, "6/8 host sync: eighth-note spacing");
        }
    }

    // 6. Mid-bar time signature change (4/4 -> 6/8) stays phase-aligned without double clicks
    {
        auto met = makeMet(3); // 4/4
        auto first = collectClicks(*met, 30000, blockSize, sampleRate, bpm, true);
        ok &= check(first.size() == 2 && first[0].isBar && !first[1].isBar, "mid-bar switch: initial 4/4 clicks");

        const auto& ts68 = SonoAudio::Metronome::getTimeSignaturePreset(5); // 6/8
        met->setTimeSignature(ts68.beatsPerBar, ts68.beatUnit);
        auto after = collectClicks(*met, 75000, blockSize, sampleRate, bpm, true);
        ok &= check(after.size() >= 6, "mid-bar switch: at least 6 clicks after switching to 6/8");
        if (after.size() >= 6) {
            ok &= check(after[0].isBar, "mid-bar switch: next click cleanly starts bar 1 of 6/8");
            for (size_t i = 1; i < 6; ++i) {
                ok &= check(!after[i].isBar, "mid-bar switch: beats 2..6 are non-bar");
                const int delta = after[i].sampleIndex - after[i - 1].sampleIndex;
                ok &= check(std::abs(delta - 12000) <= 2, "mid-bar switch: 6/8 eighth-note spacing");
            }
        }
    }

    // 7. Lock-free beat visual state tracks beatIndex, beatsPerBar, beatRemainRatio, beatCounter
    {
        auto met = makeMet(3); // 4/4, 24000 samples per beat
        std::vector<float> bufL((size_t)blockSize, 0.0f);
        std::vector<float> bufR((size_t)blockSize, 0.0f);

        auto runSamples = [&](int count) {
            for (int done = 0; done < count; done += blockSize) {
                const int n = std::min(blockSize, count - done);
                std::fill(bufL.begin(), bufL.begin() + n, 0.0f);
                std::fill(bufR.begin(), bufR.begin() + n, 0.0f);
                met->processMix(n, bufL.data(), bufR.data(), 0.0, true);
            }
        };

        // Just after beat 1 (bar accent)
        runSamples(512);
        auto st = met->getBeatVisualState();
        ok &= check(st.beatsPerBar == 4, "beat state: 4/4 reports 4 beatsPerBar");
        ok &= check(st.beatIndex == 0, "beat state: beat 1 is index 0");
        ok &= check(st.beatCounter == 1, "beat state: beatCounter == 1 after beat 1");
        ok &= check(st.beatRemainRatio > 0.9f && st.beatRemainRatio <= 1.0f,
                    "beat state: high remain ratio right after beat 1");

        // Advance to just after beat 2 (24000 + 512 total)
        runSamples(24000);
        st = met->getBeatVisualState();
        ok &= check(st.beatIndex == 1, "beat state: beat 2 is index 1");
        ok &= check(st.beatCounter == 2, "beat state: beatCounter == 2 after beat 2");

        // Advance to beat 4 (72000 + 512 total)
        runSamples(48000);
        st = met->getBeatVisualState();
        ok &= check(st.beatIndex == 3, "beat state: beat 4 is index 3");
        ok &= check(st.beatCounter == 4, "beat state: beatCounter == 4 after beat 4");

        // Wrap around to next bar beat 1 (96000 + 512 total)
        runSamples(24000);
        st = met->getBeatVisualState();
        ok &= check(st.beatIndex == 0, "beat state: wraps back to index 0 on next bar");
        ok &= check(st.beatCounter == 5, "beat state: beatCounter == 5 on bar 2 beat 1");
    }

    // 8. Subdivisions (2x, 3x, 4x) in both relative and host-sync modes
    {
        auto collectAllEvents = [&](SonoAudio::Metronome& met, int totalSamples, bool relativeTime) {
            struct Ev {
                int sampleIndex;
                float amp;
            };
            std::vector<Ev> evs;
            std::vector<float> bufL((size_t)blockSize, 0.0f);
            std::vector<float> bufR((size_t)blockSize, 0.0f);
            int lastSample = -100;
            for (int pos = 0; pos < totalSamples; pos += blockSize) {
                const int n = std::min(blockSize, totalSamples - pos);
                std::fill(bufL.begin(), bufL.begin() + n, 0.0f);
                std::fill(bufR.begin(), bufR.begin() + n, 0.0f);
                const double ppq = (pos / sampleRate) * (bpm / 60.0);
                met.processMix(n, bufL.data(), bufR.data(), ppq, relativeTime);
                for (int i = 0; i < n; ++i) {
                    const int globalSample = pos + i;
                    if (bufL[(size_t)i] > 0.08f && (globalSample - lastSample) > 8) {
                        evs.push_back({globalSample, bufL[(size_t)i]});
                        lastSample = globalSample;
                    }
                }
            }
            return evs;
        };

        for (int factor : {2, 3, 4}) {
            for (bool rel : {true, false}) {
                auto met = makeMet(3); // 4/4, 24000 samples/beat
                met->setSubdivision(factor);
                // 1 full beat + a little margin -> expect factor + 1 clicks (bar + (factor-1) subdivs + beat 2)
                auto evs = collectAllEvents(*met, 25000, rel);
                ok &= check((int)evs.size() == factor + 1, "subdivision: exact click count across 1 beat");
                if ((int)evs.size() == factor + 1) {
                    ok &= check(evs[0].amp > 0.55f, "subdivision: first click is bar accent");
                    ok &= check(evs.back().amp > 0.25f && evs.back().amp < 0.55f, "subdivision: beat 2 is main beat");
                    const int expectedStep = 24000 / factor;
                    for (int k = 1; k < factor; ++k) {
                        ok &= check(std::abs(evs[(size_t)k].sampleIndex - k * expectedStep) <= 2,
                                    "subdivision: interior click spacing");
                        ok &=
                            check(evs[(size_t)k].amp < 0.22f, "subdivision: interior click attenuated below main beat");
                    }
                }
            }
        }
    }

    // 9. Sound presets (Classic Click, Woodblock, Rimshot, Digital Beep) & sample-rate re-synthesis
    {
        auto renderOneClick = [&](SonoAudio::Metronome& met, int totalSamples) {
            std::vector<float> out((size_t)totalSamples, 0.0f);
            std::vector<float> outR((size_t)totalSamples, 0.0f);
            met.resetRelativeStart();
            met.processMix(totalSamples, out.data(), outR.data(), 0.0, true);
            return out;
        };

        auto met = makeMet(3);
        std::vector<std::vector<float>> rendered;
        for (int p = 0; p < 4; ++p) {
            met->setSoundPreset(SonoAudio::Metronome::soundPresetFromIndex(p));
            auto buf = renderOneClick(*met, 4096);
            float peak = 0.0f;
            bool allFinite = true;
            for (float s : buf) {
                if (!std::isfinite(s))
                    allFinite = false;
                peak = std::max(peak, std::abs(s));
            }
            ok &= check(allFinite, "sound preset: all samples finite");
            ok &= check(peak > 0.2f && peak <= 1.0f, "sound preset: non-silent and bounded peak");
            rendered.push_back(std::move(buf));
        }

        // Verify synthesized presets are distinct from Classic Click and from each other
        auto maxDiff = [](const std::vector<float>& a, const std::vector<float>& b) {
            float d = 0.0f;
            for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
                d = std::max(d, std::abs(a[i] - b[i]));
            return d;
        };
        ok &= check(maxDiff(rendered[0], rendered[1]) > 0.1f, "Woodblock differs from Classic Click");
        ok &= check(maxDiff(rendered[1], rendered[2]) > 0.1f, "Rimshot differs from Woodblock");
        ok &= check(maxDiff(rendered[2], rendered[3]) > 0.1f, "Digital Beep differs from Rimshot");

        // Verify Digital Beep maintains frequency (no pitch drift) when sample rate doubles 48k -> 96k
        met->setSoundPreset(SonoAudio::MetronomeSoundPreset::DigitalBeep);
        auto countZeroCrossings = [](const std::vector<float>& x, int start, int len) {
            int zc = 0;
            for (int i = start + 1; i < start + len && i < (int)x.size(); ++i)
                if ((x[(size_t)i - 1] <= 0.0f && x[(size_t)i] > 0.0f) ||
                    (x[(size_t)i - 1] >= 0.0f && x[(size_t)i] < 0.0f))
                    ++zc;
            return zc;
        };
        auto beep48 = renderOneClick(*met, 2048);
        const int zc48 = countZeroCrossings(beep48, 200, 960); // 20 ms at 48 kHz

        met->setSampleRate(96000.0);
        auto beep96 = renderOneClick(*met, 4096);
        const int zc96 = countZeroCrossings(beep96, 400, 1920); // 20 ms at 96 kHz
        ok &= check(zc48 > 40 && std::abs(zc96 - zc48) <= 4,
                    "Digital Beep preserves pitch across 48k -> 96k sample rate change");
    }

    return ok ? 0 : 1;
}
