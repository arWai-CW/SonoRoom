// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2021 Jesse Chappell

#pragma once

#include "JuceHeader.h"

#include "EffectParams.h"

namespace SonoAudio {

#ifndef MAX_CHANNELS
#define MAX_CHANNELS 64
#endif

// used to encapsulate audio processing for grouped set of audio
// is used for both local or remote audio input

struct ChannelGroupParams
{

    void setToDefaults(bool isplugin);

    ValueTree getValueTree() const;
    void setFromValueTree(const ValueTree & item);

    String getValueTreeKey() const;

    ValueTree getChannelLayoutValueTree();
    void setFromChannelLayoutValueTree(const ValueTree & layoutval);

    void clampChannelBounds();

    // group info
    String name;
    int chanStartIndex = 0; // source channel
    int numChannels = 1;
    bool isMetronome = false;

    bool muted = false;
    bool soloed = false;

    // input gain
    float gain = 1.0f;

    // panning (0.0 is centered, -1 is left, 1 is right)
    // used when numChannels != 2
    float pan[MAX_CHANNELS] = { 0.0f };
    // used when numChannels == 2
    float panStereo[2] = {-1.0f, 1.0f }; // only use 2
    float panStereoHalfWidth = 1.0f; // baseline half-width preserved across Room Mixer panning
    float centerPanLaw = 0.596f; // center pan attenuation (default -4.5dB)

    int panDestStartIndex = 0; // destination channel index
    int panDestChannels = 2; // destination number of channels

    bool sendMainMix = true; // used for remote peers

    // polarity invert
    bool invertPolarity = false;

    // monitoring level
    float monitor = 1.0f;
    int monDestStartIndex = 0; // destination channel index
    int monDestChannels = 2; // destination number of channels

    // monitoring delay
    DelayParams monitorDelayParams;


};


class ChannelGroup
{
public:

    ChannelGroup();


    void init(double sampleRate);
    void reset();

    struct ProcessState
    {
        float lastlevel = 0.0f;
        float lastpan[MAX_CHANNELS] = { 0.0f };
        float laststereopan[2] = { 0.0f };
        float lastPanGainFactor = 1.0f;
    };

    void processBlock(AudioBuffer<float>& frombuffer, AudioBuffer<float>& tobuffer, int destStartChan, int destNumChans,
                      int numSamples, float gainfactor, ProcessState* procstate = nullptr);

    void processPan (AudioBuffer<float>& frombuffer, int fromStartChan, AudioBuffer<float>& tobuffer, int destStartChan, int destNumChans, int numSamples, float gainfactor, ProcessState * procstate=nullptr);

    void processMonitor(AudioBuffer<float>& frombuffer, int fromStartChan, AudioBuffer<float>& tobuffer,
                        int destStartChan, int destNumChans, int numSamples, float gainfactor,
                        ProcessState* procstate = nullptr);

    // shallow copy of parameters and state
    // Non-realtime: commits monitor delay and may allocate.
    void copyParametersFrom(const ChannelGroup& other);

    void commitAllParams();
    void commitMonitorDelayParams();

    ChannelGroupParams params;

    ProcessState mainProcState;
    ProcessState monProcState;

    // monitoring delay
    void setMonitoringDelayEnabled(bool enabled, int numchans);
    void setMonitoringDelayTimeMs(double delayms);
    std::unique_ptr<juce::dsp::DelayLine<float,juce::dsp::DelayLineInterpolationTypes::None> > monitorDelayLine;
    double _monitorDelayTimeSamples = 0.0;
    int _monitorDelayChans = 0;
    std::atomic<bool>  _monitorDelayTimeChanged { false };
    bool  _monitorDelayTimeChanging = false;
    std::atomic<bool>  _monitorDelayActive  { false };
    bool   _monitorDelayLastActive = false;
    SpinLock _monitorDelayLock;

    AudioBuffer<float> delayWorkBuffer;


    double sampleRate = 48000.0;
};

}
