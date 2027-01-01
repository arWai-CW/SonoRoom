// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell


#include "Metronome.h"
#include <algorithm>
#include <cmath>
//#include "utility.h"

using namespace SonoAudio;

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;

// Short cosine fade over the tail of a click buffer so playback stopping on the last
// sample never produces a step (pop) at the buffer end.
float tailFadeGain(int i, int numSamples, int fadeSamples) noexcept
{
    if (fadeSamples <= 0 || i < numSamples - fadeSamples)
        return 1.0f;
    const double x = (double)(i - (numSamples - fadeSamples)) / (double)fadeSamples;
    const double kPi = kTwoPi * 0.5;
    return (float)(0.5 * (1.0 + std::cos(kPi * x)));
}

// Deterministic xorshift32 noise generator for rimshot transients (no std::rand global state).
float nextDeterministicNoise(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (static_cast<float>(state & 0x00ffffffU) / 8388608.0f) - 1.0f;
}

void synthesizeWoodblock(AudioSampleBuffer& buf, double sr, double freq1, double freq2, double decayMs, float amp)
{
    const int numSamples = std::max(16, (int)std::lrint(sr * std::min(0.08, (decayMs * 5.0) / 1000.0)));
    buf.setSize(1, numSamples, false, true, false);
    float* dst = buf.getWritePointer(0);
    const double decaySamples = std::max(1.0, sr * (decayMs / 1000.0));
    const double attackSamples = std::max(1.0, sr * 0.0008); // 0.8 ms crisp attack
    const int fadeSamples = std::max(4, std::min(numSamples / 4, (int)std::lrint(sr * 0.003)));
    for (int i = 0; i < numSamples; ++i) {
        const double t = i / sr;
        const double attack = std::min(1.0, i / attackSamples);
        const double env = attack * std::exp(-i / decaySamples);
        const double body = 0.72 * std::sin(kTwoPi * freq1 * t) + 0.28 * std::sin(kTwoPi * freq2 * t);
        const double click = 0.35 * std::exp(-i / std::max(1.0, sr * 0.0018)) * std::sin(kTwoPi * freq2 * 1.45 * t);
        const double gain = env * (double)tailFadeGain(i, numSamples, fadeSamples);
        dst[i] = (float)std::clamp((body + click) * gain * amp, -0.95, 0.95);
    }
}

void synthesizeRimshot(AudioSampleBuffer& buf, double sr, double bodyFreq, double crackFreq, double decayMs, float amp,
                       uint32_t seed)
{
    const int numSamples = std::max(16, (int)std::lrint(sr * std::min(0.07, (decayMs * 4.5) / 1000.0)));
    buf.setSize(1, numSamples, false, true, false);
    float* dst = buf.getWritePointer(0);
    const double bodyDecay = std::max(1.0, sr * (decayMs / 1000.0));
    const double noiseDecay = std::max(1.0, sr * (decayMs * 0.38 / 1000.0));
    const double attackSamples = std::max(1.0, sr * 0.0004);
    const int fadeSamples = std::max(4, std::min(numSamples / 4, (int)std::lrint(sr * 0.004)));
    uint32_t rng = seed != 0 ? seed : 0x12345678U;
    float prevNoise = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
        const double t = i / sr;
        const double attack = std::min(1.0, i / attackSamples);
        const float rawNoise = nextDeterministicNoise(rng);
        const float hpNoise = rawNoise - 0.82f * prevNoise;
        prevNoise = rawNoise;
        const double noiseTerm = 0.65 * hpNoise * std::exp(-i / noiseDecay);
        const double bodyTerm = (0.55 * std::sin(kTwoPi * bodyFreq * t) + 0.30 * std::sin(kTwoPi * crackFreq * t)) *
                                std::exp(-i / bodyDecay);
        const double gain = attack * (double)tailFadeGain(i, numSamples, fadeSamples);
        dst[i] = (float)std::clamp((noiseTerm + bodyTerm) * gain * amp, -0.95, 0.95);
    }
}

void synthesizeDigitalBeep(AudioSampleBuffer& buf, double sr, double freq, double durationMs, float amp)
{
    const int numSamples = std::max(16, (int)std::lrint(sr * (durationMs / 1000.0)));
    buf.setSize(1, numSamples, false, true, false);
    float* dst = buf.getWritePointer(0);
    const int fadeSamples = std::max(4, std::min(numSamples / 4, (int)std::lrint(sr * 0.002)));
    for (int i = 0; i < numSamples; ++i) {
        const double t = i / sr;
        double env = 1.0;
        if (i < fadeSamples)
            env = (double)i / (double)fadeSamples;
        else if (i >= numSamples - fadeSamples)
            env = (double)(numSamples - 1 - i) / (double)fadeSamples;
        const double wave = 0.85 * std::sin(kTwoPi * freq * t) + 0.15 * std::sin(kTwoPi * freq * 2.0 * t);
        dst[i] = (float)std::clamp(wave * env * amp, -0.95, 0.95);
    }
}
} // namespace

const std::array<MetronomeTimeSignature, 9>& Metronome::getTimeSignaturePresets()
{
    static const std::array<MetronomeTimeSignature, 9> presets {{
        { "Off",  1, 4 },
        { "2/4",  2, 4 },
        { "3/4",  3, 4 },
        { "4/4",  4, 4 },
        { "5/4",  5, 4 },
        { "6/8",  6, 8 },
        { "7/8",  7, 8 },
        { "9/8",  9, 8 },
        { "12/8", 12, 8 },
    }};
    return presets;
}

const MetronomeTimeSignature& Metronome::getTimeSignaturePreset(int index)
{
    const auto& presets = getTimeSignaturePresets();
    const int clamped = std::max(0, std::min((int) presets.size() - 1, index));
    return presets[(size_t) clamped];
}

StringArray Metronome::getTimeSignatureChoices()
{
    StringArray choices;
    for (const auto& preset : getTimeSignaturePresets())
        choices.add(preset.label);
    return choices;
}

StringArray Metronome::getSoundPresetChoices()
{
    return StringArray{"Classic Click", "Woodblock", "Rimshot", "Digital Beep"};
}

MetronomeSoundPreset Metronome::soundPresetFromIndex(int index)
{
    const int clamped = std::clamp(index, 0, 3);
    return static_cast<MetronomeSoundPreset>(clamped);
}

StringArray Metronome::getSubdivisionChoices()
{
    return StringArray{"1x", "2x", "3x", "4x"};
}

int Metronome::subdivisionFactorFromIndex(int index)
{
    const int clamped = std::clamp(index, 0, 3);
    return clamped + 1;
}

Metronome::Metronome(double samplerate)
    : blockSize(0), sampleRate(samplerate > 0.0 ? samplerate : 44100.0), mTempo(0), mBeatsPerBar(1), mBeatUnit(4),
      mSubdivision(1), mSubdivGain(0.55f), mSoundPreset(MetronomeSoundPreset::ClassicClick), mGain(1.0f),
      mPendingGain(1.0f), mCurrentBarRemainRatio(0), mCurrentBeatRemainRatio(0), mCurrBeatPos(0)
{
    tempBuffer.setSize(1, 4096);
}

Metronome::~Metronome()
{
}

void Metronome::setSampleRate(double rate)
{
    if (rate <= 0.0)
        return;
    const ScopedLock slock(mSampleLock);
    if (std::abs(sampleRate - rate) <= 1e-6)
        return;
    sampleRate = rate;
    if (mSoundPreset != MetronomeSoundPreset::ClassicClick)
        rebuildActiveSoundBuffersLocked();
}

//void processData (int nframes, const signed short int *indata);

void Metronome::setGain(float val, bool force)
{
    mPendingGain = val;
    if (force) {
        mGain = val;
    }
}

void Metronome::setSubdivision(int subdivFactor)
{
    mSubdivision = std::clamp(subdivFactor, 1, 4);
}

void Metronome::setSubdivisionGain(float gain)
{
    mSubdivGain = std::clamp(gain, 0.0f, 1.0f);
}

void Metronome::setSoundPreset(MetronomeSoundPreset preset)
{
    const ScopedLock slock(mSampleLock);
    if (mSoundPreset == preset && beatSoundBuffer.getNumSamples() > 0)
        return;
    mSoundPreset = preset;
    rebuildActiveSoundBuffersLocked();
}

MetronomeBeatState Metronome::getBeatVisualState() const noexcept
{
    MetronomeBeatState state;
    state.beatIndex = mAtomicBeatIndex.load(std::memory_order_relaxed);
    state.beatsPerBar = mAtomicBeatsPerBar.load(std::memory_order_relaxed);
    state.beatRemainRatio = mAtomicBeatRemainRatio.load(std::memory_order_relaxed);
    state.beatCounter = mAtomicBeatCounter.load(std::memory_order_relaxed);
    return state;
}

// the timestamp passed in should be relative to time zero for the current tempo
void Metronome::processMix (int nframes, float * inOutDataL, float * inOutDataR, const double beatTime, bool relativeTime)
{
    const ScopedTryLock slock (mSampleLock);

    if (!slock.isLocked() || beatSoundBuffer.getNumSamples() == 0 || mTempo == 0.0) {
	    //cerr << "samples locked, not rendering" << endl;
	    return;
    }

    // just in case, shouldn't ever happen
    if (tempBuffer.getNumSamples() < nframes) {
        tempBuffer.setSize(1, nframes);
    }

    tempBuffer.clear(0, nframes);

    int frames = nframes;

    const int beatsPerBar = std::max(1, mBeatsPerBar);
    const double beatScale = std::max(1, mBeatUnit) / 4.0;
    const double scaledBeatTime = beatTime * beatScale;
    const int subdivFactor = std::clamp(mSubdivision, 1, 4);

    double beatInt;
    double barInt;
    double beatFrac = modf(scaledBeatTime, &beatInt);
    double barFrac = modf(scaledBeatTime / beatsPerBar, &barInt);
    if (beatFrac < 0.0) beatFrac += 1.0;
    if (barFrac < 0.0) barFrac += 1.0;

    double framesInBeatF = (sampleRate * 60.0) / (mTempo * beatScale);
    long framesInBeat = std::max(1L, (long) lrint(framesInBeatF));
    long framesInBar = beatsPerBar * framesInBeat;

    long framesUntilBeat;
    long framesUntilBar;

    if (relativeTime) {

        framesUntilBar = (long) lrint(mCurrentBarRemainRatio * framesInBar);
        framesUntilBeat = (long) lrint(mCurrentBeatRemainRatio * framesInBeat);
    }
    else {
        framesUntilBar =  (long) lrint(fmod(1.0 - barFrac, 1.0) * framesInBar);;
        framesUntilBeat = (long) lrint(fmod(1.0 - beatFrac, 1.0) * framesInBeat);

        //DBG("Beattime: " << beatTime << " framesuntilbeat: " << framesUntilBeat << "  beatfrac: " << beatFrac);
        mCurrBeatPos = beatTime;
    }

    if (framesUntilBeat != framesUntilBar && abs(framesUntilBeat - framesUntilBar) < framesInBeat / 2) {
        // force the framesuntilbar to be equal to framesuntilbeat if they are close but not equal
        framesUntilBar = framesUntilBeat;
    }

    auto nextSubdivDistance = [&](long curFramesUntilBeat, bool strictlyAfter) -> long {
        if (subdivFactor <= 1 || framesInBeat <= subdivFactor)
            return curFramesUntilBeat;
        const long elapsed = framesInBeat - curFramesUntilBeat;
        for (int k = 1; k < subdivFactor; ++k) {
            const long posK = (long)lrint((k * framesInBeatF) / (double)subdivFactor);
            if (posK <= 0 || posK >= framesInBeat)
                continue;
            if (strictlyAfter ? (posK > elapsed) : (posK >= elapsed))
                return posK - elapsed;
        }
        return curFramesUntilBeat;
    };

    float * metbuf = tempBuffer.getWritePointer(0);

    while (frames > 0)
    {
        if (framesUntilBar == 0 )
        {
            framesUntilBar = framesInBar;

            if (mBeatsPerBar > 1) {
                // start playback of bar sample
                framesUntilBeat = framesInBeat; // also reset beat so it doesn't play with the bar

                mBarState.sampleRemain = mBarState.sampleLength;
                mBarState.samplePos = 0;
                mAtomicBeatCounter.fetch_add(1, std::memory_order_relaxed);
                //printf("Starting bar playout for tempo %g  TS: %ld\n", mTempo, iTimestamp);
            }
        }

        if (framesUntilBeat == 0)
        {
            framesUntilBeat = framesInBeat;
            // start playback of beat sample

            mBeatState.sampleRemain = mBeatState.sampleLength;
            mBeatState.samplePos = 0;
            mAtomicBeatCounter.fetch_add(1, std::memory_order_relaxed);
            // printf("Starting beat playout  for tempo %g   TS: %ld \n", mTempo, iTimestamp);
        }

        long framesUntilSubdiv = framesUntilBeat;
        if (subdivFactor > 1) {
            framesUntilSubdiv = nextSubdivDistance(framesUntilBeat, false);
            if (framesUntilSubdiv == 0) {
                if (mSubdivState.sampleData != nullptr && mSubdivState.sampleLength > 0) {
                    mSubdivState.sampleRemain = mSubdivState.sampleLength;
                    mSubdivState.samplePos = 0;
                }
                framesUntilSubdiv = nextSubdivDistance(framesUntilBeat, true);
            }
        }

        // run enough samples to get to start of next beat/bar/subdiv or what's left
        long n = std::max(
            (long)1, std::min((long)frames, std::min(framesUntilBar, std::min(framesUntilBeat, framesUntilSubdiv))));

        if (mBarState.sampleRemain > 0)
        {
            // playing bar sound
            long barn = std::min (n, mBarState.sampleRemain);
            for (long i = 0; i < barn; ++i)
            {
                metbuf[i] += mBarState.sampleData[mBarState.samplePos + i];
            }

            mBarState.sampleRemain -= barn;
            mBarState.samplePos += barn;
        }

        if (mBeatState.sampleRemain > 0) {
            // playing beat sound
            long beatn = std::min (n, mBeatState.sampleRemain);
            for (long i = 0; i < beatn; ++i)
            {
                metbuf[i] +=  mBeatState.sampleData[mBeatState.samplePos + i];
            }

            mBeatState.sampleRemain -= beatn;
            mBeatState.samplePos += beatn;
        }

        if (mSubdivState.sampleRemain > 0) {
            // playing subdivision sound with independent attenuation gain
            long subn = std::min(n, mSubdivState.sampleRemain);
            const float subGain = mSubdivGain;
            for (long i = 0; i < subn; ++i) {
                metbuf[i] += mSubdivState.sampleData[mSubdivState.samplePos + i] * subGain;
            }

            mSubdivState.sampleRemain -= subn;
            mSubdivState.samplePos += subn;
        }

        framesUntilBar -= n;
        framesUntilBeat -= n;
        frames -= n;
        //pInOutL += n;
        //pInOutR += n;
        metbuf += n;
    }

    // apply gain
    if (abs(mPendingGain - mGain) > 0.0001f) {
        tempBuffer.applyGainRamp(0, nframes, mGain, mPendingGain);
        mGain = mPendingGain;
    }
    else if (mGain != 1.0f){
        tempBuffer.applyGain(0, nframes, mGain);
    }

    // add to audio data going out
    FloatVectorOperations::add(inOutDataL, tempBuffer.getReadPointer(0), nframes);
    if (inOutDataR != inOutDataL) {
        FloatVectorOperations::add(inOutDataR, tempBuffer.getReadPointer(0), nframes);
    }

    mCurrentBarRemainRatio = framesUntilBar / (double)framesInBar;
    mCurrentBeatRemainRatio = framesUntilBeat / (double)framesInBeat;

    const double barProgress = std::clamp(1.0 - mCurrentBarRemainRatio, 0.0, 0.999999);
    const int currentBeatIdx =
        (beatsPerBar > 1) ? std::clamp((int)std::floor(barProgress * beatsPerBar + 1e-6), 0, beatsPerBar - 1) : 0;
    mAtomicBeatIndex.store(currentBeatIdx, std::memory_order_relaxed);
    mAtomicBeatsPerBar.store(beatsPerBar, std::memory_order_relaxed);
    mAtomicBeatRemainRatio.store((float)std::clamp(mCurrentBeatRemainRatio, 0.0, 1.0), std::memory_order_relaxed);

    if (relativeTime) {
        mCurrBeatPos += nframes / framesInBeatF;
    }
}

void Metronome::resetRelativeStart(double startBeatPos)
{
    mCurrBeatPos = startBeatPos;
    mCurrentBarRemainRatio = 0.0;
    mCurrentBeatRemainRatio = fmod(1.0 - fmod(mCurrBeatPos, 1.0), 1.0);
    mCurrentBarRemainRatio = fmod(1.0 - fmod(mCurrBeatPos / mBeatsPerBar, 1.0), 1.0);
    mAtomicBeatIndex.store(0, std::memory_order_relaxed);
    mAtomicBeatsPerBar.store(std::max(1, mBeatsPerBar), std::memory_order_relaxed);
    mAtomicBeatRemainRatio.store(0.0f, std::memory_order_relaxed);
}

void Metronome::setRemainRatios(double barRemain, double beatRemain)
{
    mCurrentBarRemainRatio = barRemain;
    mCurrentBeatRemainRatio = beatRemain;

    mCurrBeatPos = (1.0 - barRemain) * mBeatsPerBar;
}


void Metronome::setTempo(double bpm)
{
    mTempo = bpm;
}

void Metronome::setBeatsPerBar(int num)
{
    const int clamped = std::max(1, num);
    if (clamped == mBeatsPerBar)
        return;
    mBeatsPerBar = clamped;
    mCurrentBarRemainRatio = mCurrentBeatRemainRatio / (double) mBeatsPerBar;
    mAtomicBeatsPerBar.store(mBeatsPerBar, std::memory_order_relaxed);
}

void Metronome::setBeatUnit(int unit)
{
    const int clamped = (unit == 8) ? 8 : 4;
    if (clamped == mBeatUnit)
        return;
    mBeatUnit = clamped;
    mCurrentBarRemainRatio = mCurrentBeatRemainRatio / (double) std::max(1, mBeatsPerBar);
}

void Metronome::setTimeSignature(int beatsPerBar, int beatUnit)
{
    const int clampedBeats = std::max(1, beatsPerBar);
    const int clampedUnit = (beatUnit == 8) ? 8 : 4;
    if (clampedBeats == mBeatsPerBar && clampedUnit == mBeatUnit)
        return;
    mBeatsPerBar = clampedBeats;
    mBeatUnit = clampedUnit;
    mCurrentBarRemainRatio = mCurrentBeatRemainRatio / (double) mBeatsPerBar;
    mAtomicBeatsPerBar.store(mBeatsPerBar, std::memory_order_relaxed);
}

void Metronome::bindSampleStatesLocked()
{
    mBarState.sampleData = barSoundBuffer.getNumSamples() > 0 ? barSoundBuffer.getWritePointer(0) : nullptr;
    mBarState.sampleLength = barSoundBuffer.getNumSamples();
    mBarState.samplePos = 0;
    mBarState.sampleRemain = 0;

    mBeatState.sampleData = beatSoundBuffer.getNumSamples() > 0 ? beatSoundBuffer.getWritePointer(0) : nullptr;
    mBeatState.sampleLength = beatSoundBuffer.getNumSamples();
    mBeatState.samplePos = 0;
    mBeatState.sampleRemain = 0;

    mSubdivState.sampleData = subdivSoundBuffer.getNumSamples() > 0 ? subdivSoundBuffer.getWritePointer(0) : nullptr;
    mSubdivState.sampleLength = subdivSoundBuffer.getNumSamples();
    mSubdivState.samplePos = 0;
    mSubdivState.sampleRemain = 0;
}

void Metronome::synthesizePresetLocked(MetronomeSoundPreset preset)
{
    const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    switch (preset) {
    case MetronomeSoundPreset::Woodblock:
        synthesizeWoodblock(barSoundBuffer, sr, 1180.0, 2360.0, 18.0, 0.85f);
        synthesizeWoodblock(beatSoundBuffer, sr, 880.0, 1760.0, 16.0, 0.72f);
        synthesizeWoodblock(subdivSoundBuffer, sr, 1480.0, 2960.0, 10.0, 0.70f);
        break;
    case MetronomeSoundPreset::Rimshot:
        synthesizeRimshot(barSoundBuffer, sr, 440.0, 2800.0, 24.0, 0.88f, 0x9e3779b9U);
        synthesizeRimshot(beatSoundBuffer, sr, 340.0, 2100.0, 20.0, 0.72f, 0x85ebca6bU);
        synthesizeRimshot(subdivSoundBuffer, sr, 520.0, 3200.0, 12.0, 0.68f, 0xc2b2ae35U);
        break;
    case MetronomeSoundPreset::DigitalBeep:
        synthesizeDigitalBeep(barSoundBuffer, sr, 1760.0, 32.0, 0.78f);
        synthesizeDigitalBeep(beatSoundBuffer, sr, 1046.5, 26.0, 0.62f);
        synthesizeDigitalBeep(subdivSoundBuffer, sr, 1318.5, 18.0, 0.60f);
        break;
    case MetronomeSoundPreset::ClassicClick:
    default:
        break;
    }
}

void Metronome::rebuildActiveSoundBuffersLocked()
{
    if (mSoundPreset == MetronomeSoundPreset::ClassicClick) {
        if (classicBarSoundBuffer.getNumSamples() > 0)
            barSoundBuffer.makeCopyOf(classicBarSoundBuffer);
        if (classicBeatSoundBuffer.getNumSamples() > 0) {
            beatSoundBuffer.makeCopyOf(classicBeatSoundBuffer);
            subdivSoundBuffer.makeCopyOf(classicBeatSoundBuffer);
        }
    } else {
        synthesizePresetLocked(mSoundPreset);
    }
    bindSampleStatesLocked();
}

void Metronome::loadBeatSoundFromBinaryData(const void* data, size_t sizeBytes)
{
    const ScopedLock slock (mSampleLock);

    WavAudioFormat wavFormat;
    std::unique_ptr<AudioFormatReader> reader (wavFormat.createReaderFor (new MemoryInputStream (data, sizeBytes, false), true));
    if (reader.get() != nullptr)
    {
        classicBeatSoundBuffer.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
        reader->read(&classicBeatSoundBuffer, 0, (int)reader->lengthInSamples, 0, true, true);
        DBG("Read beat sound of " << classicBeatSoundBuffer.getNumSamples() << " samples");
        if (mSoundPreset == MetronomeSoundPreset::ClassicClick) {
            beatSoundBuffer.makeCopyOf(classicBeatSoundBuffer);
            subdivSoundBuffer.makeCopyOf(classicBeatSoundBuffer);
            bindSampleStatesLocked();
        }
    }
}

void Metronome::loadBarSoundFromBinaryData(const void* data, size_t sizeBytes)
{
    const ScopedLock slock (mSampleLock);

    WavAudioFormat wavFormat;
    std::unique_ptr<AudioFormatReader> reader (wavFormat.createReaderFor (new MemoryInputStream (data, sizeBytes, false), true));
    if (reader.get() != nullptr)
    {
        classicBarSoundBuffer.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
        reader->read(&classicBarSoundBuffer, 0, (int)reader->lengthInSamples, 0, true, true);
        DBG("Read bar sound of " << classicBarSoundBuffer.getNumSamples() << " samples");
        if (mSoundPreset == MetronomeSoundPreset::ClassicClick) {
            barSoundBuffer.makeCopyOf(classicBarSoundBuffer);
            bindSampleStatesLocked();
        }
    }
}
