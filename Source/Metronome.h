// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#pragma once

#include "JuceHeader.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace SonoAudio
{
    struct MetronomeTimeSignature
    {
        const char* label;
        int beatsPerBar; // 1 = no bar accent ("Off")
        int beatUnit;    // 4 = quarter note (1x BPM), 8 = eighth note (2x BPM)
    };

    enum class MetronomeSoundPreset : int {
        ClassicClick = 0,
        Woodblock = 1,
        Rimshot = 2,
        DigitalBeep = 3,
    };

    enum class MetronomeSubdivision : int {
        Off = 0,
        Eighth = 1,
        Triplet = 2,
        Sixteenth = 3,
    };

    struct MetronomeBeatState {
        int beatIndex = 0;            // 0-based beat index within current bar (0..beatsPerBar-1)
        int beatsPerBar = 1;          // 1 = "Off" (no bar accent), 2..12
        float beatRemainRatio = 0.0f; // 1.0 right at beat trigger -> 0.0 just before next beat
        uint32_t beatCounter = 0;     // monotonically incremented on each main beat trigger
        bool active = false;          // set by processor/UI layer
    };

    class Metronome	{
    public:
        static constexpr int defaultTimeSignatureIndex = 3; // 4/4
        static constexpr int defaultSoundPresetIndex = 0;   // Classic Click
        static constexpr int defaultSubdivisionIndex = 0;   // 1x (Off)

        static const std::array<MetronomeTimeSignature, 9>& getTimeSignaturePresets();
        static const MetronomeTimeSignature& getTimeSignaturePreset(int index);
        static StringArray getTimeSignatureChoices();

        static StringArray getSoundPresetChoices();
        static MetronomeSoundPreset soundPresetFromIndex(int index);

        static StringArray getSubdivisionChoices();
        static int subdivisionFactorFromIndex(int index);

        Metronome(double samplerate=44100.0);
        virtual ~Metronome();

        //void processData (int nframes, const signed short int *indata);

        void setSampleRate(double rate);
        double getSampleRate() const { return sampleRate; }

        // the timestamp passed in should be relative to time zero for the current tempo
        // now beat-time instead!
        void processMix (int nframes, float * inOutDataL, float * inOutDataR, const double beatTime, bool relativeTime=false);

        void setTempo(double bpm);
        double getTempo() const { return mTempo; }

        void setBeatsPerBar(int num);
        int getBeatsPerBar() const { return mBeatsPerBar; }

        void setBeatUnit(int unit);
        int getBeatUnit() const { return mBeatUnit; }

        void setTimeSignature(int beatsPerBar, int beatUnit);

        void setSubdivision(int subdivFactor);
        int getSubdivision() const { return mSubdivision; }

        void setSubdivisionGain(float gain);
        float getSubdivisionGain() const { return mSubdivGain; }

        void setSoundPreset(MetronomeSoundPreset preset);
        MetronomeSoundPreset getSoundPreset() const { return mSoundPreset; }

        void resetRelativeStart(double startBeatPos = 0.0);
        void setRemainRatios(double barRemain, double beatRemain);

        double getCurrBeatPos() const { return mCurrBeatPos; }
        MetronomeBeatState getBeatVisualState() const noexcept;

        void setGain(float val, bool force=false);
        float getGain() const { return mPendingGain; }

        // loads the sampleset containing the samples to use for the click.
        // they must have labels corresponding to the interval they will sound
        //  "beat" and "bar" (optional)
        //bool loadSampleSet(const SampleSetInfo & sinfo);

        //const SampleSetInfo & getCurrentSamplesetInfo() const { return m_sampleSet.getInfo(); }

        void loadBeatSoundFromBinaryData(const void* data, size_t sizeBytes);
        void loadBarSoundFromBinaryData(const void* data, size_t sizeBytes);

    protected:
        void rebuildActiveSoundBuffersLocked();
        void synthesizePresetLocked(MetronomeSoundPreset preset);
        void bindSampleStatesLocked();

        int  blockSize;
        double sampleRate;

        double mTempo;
        int  mBeatsPerBar;
        int  mBeatUnit;
        int mSubdivision;
        float mSubdivGain;
        MetronomeSoundPreset mSoundPreset;
        float mGain;
        volatile float mPendingGain;

        double mCurrentBarRemainRatio;
        double mCurrentBeatRemainRatio;

        double mCurrBeatPos;

        std::atomic<int> mAtomicBeatIndex{0};
        std::atomic<int> mAtomicBeatsPerBar{1};
        std::atomic<float> mAtomicBeatRemainRatio{0.0f};
        std::atomic<uint32_t> mAtomicBeatCounter{0};

        AudioSampleBuffer classicBeatSoundBuffer;
        AudioSampleBuffer classicBarSoundBuffer;

        AudioSampleBuffer beatSoundBuffer;
        AudioSampleBuffer barSoundBuffer;
        AudioSampleBuffer subdivSoundBuffer;

        AudioSampleBuffer tempBuffer;

        //SampleSet  m_sampleSet;
        //NonBlockingLock  mSampleLock;
        CriticalSection mSampleLock;

        struct SampleState
        {
            SampleState() : sampleData(0), samplePos(0), sampleRemain(0), sampleLength(0) {}
            ~SampleState() { }
            float * sampleData; // not owned by us
            long samplePos;
            long sampleRemain;
            long sampleLength;
        };

        SampleState mBeatState;
        SampleState mBarState;
        SampleState mSubdivState;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Metronome)
    };
}
