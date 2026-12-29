// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2021 Jesse Chappell


#include "ChannelGroup.h"

static String nameKey("name");

static String gainKey("gain");
static String channelStartIndexKey("chanstart");
static String numChannelsKey("numchan");
static String monitorLevelKey("monitorlev");
static String peerMonoPanKey("pan");
static String peerPan1Key("span1");
static String peerPan2Key("span2");
static String peerPanHalfWidthKey("spanhw");
static String panDestStartKey("pandeststart");
static String panDestChannelsKey("pandestchans");
static String monDestStartKey("mondeststart");
static String monDestChannelsKey("mondestchans");
static String sendMainMixKey("sendmainmix");
static String invertPolarityKey("invertpolarity");
static String mutedKey("muted");


static String stereoPanListKey("StereoPanners");

static String panStateKey("Panner");
static String panAttrKey("pan");

static String monDelayStateKey("MonitorDelayState");

static String inputChannelGroupsStateKey("InputChannelGroups");
static String channelGroupStateKey("ChannelGroup");
static String numChanGroupsKey("numChanGroups");

static String layoutGroupsKey("Layout");


#define MAX_DELAY_SAMPLES 240000 // 5 seconds at 48k

using namespace SonoAudio;

ChannelGroup::ChannelGroup()
{
}

// copy assignment
void ChannelGroup::copyParametersFrom(const ChannelGroup& other)
{
    params = other.params;
    commitMonitorDelayParams();
}

void ChannelGroupParams::setToDefaults(bool /*isplugin*/)
{
    monitorDelayParams.enabled = false;
    monitorDelayParams.delayTimeMs = 0.0;
}

void ChannelGroup::init(double sampRate)
{
    sampleRate = sampRate;
    reset();
    commitMonitorDelayParams();
}

void ChannelGroup::reset()
{
    mainProcState.lastPanGainFactor = 1.0f;
    monProcState.lastPanGainFactor = 1.0f;
}

void ChannelGroup::setMonitoringDelayEnabled(bool enabled, int numchans)
{
    if (enabled) {
        if (!monitorDelayLine) {
            // need to initialize it
            monitorDelayLine = std::make_unique<juce::dsp::DelayLine<float,juce::dsp::DelayLineInterpolationTypes::None> >(MAX_DELAY_SAMPLES);
            monitorDelayLine->setDelay(_monitorDelayTimeSamples);

            juce::dsp::ProcessSpec delayspec = { sampleRate, 4096, (juce::uint32) numchans };
            monitorDelayLine->prepare(delayspec);

            _monitorDelayChans = numchans;
            delayWorkBuffer.setSize(numchans, 4096, false, false, true);
        }
        else if (_monitorDelayChans != numchans) {
            juce::dsp::ProcessSpec delayspec = { sampleRate, 4096, (juce::uint32) numchans };
            monitorDelayLine->prepare(delayspec);
            monitorDelayLine->reset();
            _monitorDelayChans = numchans;
            delayWorkBuffer.setSize(numchans, 4096, false, false, true);
        }

        


        // if monitorDelayActive is ever true, it means it has already been initialized
        params.monitorDelayParams.enabled = true;
        _monitorDelayActive = true;
    }
    else {
        params.monitorDelayParams.enabled = false;
        _monitorDelayActive = false;
    }
}

void ChannelGroup::setMonitoringDelayTimeMs(double delayms)
{
    params.monitorDelayParams.delayTimeMs = delayms;
    auto newsamps = 1e-3 * delayms * sampleRate;
    if ( fabs(_monitorDelayTimeSamples - newsamps) > 1) {
        _monitorDelayTimeSamples = jmin(newsamps, (double)MAX_DELAY_SAMPLES);
        _monitorDelayTimeChanged = true;
    }
}


void ChannelGroup::processBlock (AudioBuffer<float>& frombuffer,
                                 AudioBuffer<float>& tobuffer, int destStartChan, int destNumChans,
                                 int numSamples, float gainfactor, ProcessState * oprocstate)
{
    // called from audio thread context

    auto & procstate = oprocstate != nullptr ? *oprocstate : mainProcState;

    int chstart = params.chanStartIndex;
    int numchan = params.numChannels;
    const int frombufNumChan = frombuffer.getNumChannels();
    const int tobufNumChan = tobuffer.getNumChannels();
    // apply input gain


    float dogain = (params.muted ? 0.0f : params.gain) * gainfactor;
    //dogain = 0.0f;

    dogain *= params.invertPolarity ? -1.0f : 1.0f;

    if (&frombuffer == &tobuffer) {
        // inplace, just apply gain, ignore destchans
        for (int i = chstart; i < chstart+numchan && i < frombufNumChan ; ++i) {
            tobuffer.applyGainRamp(i, 0, numSamples, procstate.lastlevel, dogain);
        }
    }
    else {
        for (int i = chstart, desti=destStartChan; i < chstart+numchan && i < frombufNumChan && desti < destStartChan+destNumChans && desti < tobufNumChan; ++i, ++desti) {
            tobuffer.addFromWithRamp(desti, 0, frombuffer.getReadPointer(i), numSamples, procstate.lastlevel, dogain);
        }
    }


    procstate.lastlevel = dogain;
}

void ChannelGroup::processPan (AudioBuffer<float>& frombuffer, int fromStartChan,
                               AudioBuffer<float>& tobuffer, int destStartChan, int destNumChans,
                               int numSamples, float gainfactor, ProcessState * oprocstate)
{
    int fromNumChan = frombuffer.getNumChannels();
    int toNumChan = tobuffer.getNumChannels();

    if (fromNumChan == 0) return;

    auto & procstate = oprocstate != nullptr ? *oprocstate : mainProcState;


    const bool gainChanged = fabsf(gainfactor - procstate.lastPanGainFactor) > 0.00001f;

    if (destNumChans == 2) {
        //tobuffer.clear(0, numSamples);

        for (int channel = destStartChan; channel < destStartChan + destNumChans && channel < toNumChan; ++channel) {
            int pani = 0;
            for (int i=fromStartChan; i < fromStartChan + params.numChannels && i < fromNumChan; ++i, ++pani) {
                const float upan = (params.numChannels != 2 ? params.pan[pani] : i==fromStartChan ? params.panStereo[0] : params.panStereo[1]);
                const float lastpan = (params.numChannels != 2 ? procstate.lastpan[pani] : i==fromStartChan ? procstate.laststereopan[0] : procstate.laststereopan[1]);

                // -1 is left, 1 is right
                float pgain = channel == destStartChan ? (upan >= 0.0f ? (1.0f - upan) : 1.0f) : (upan >= 0.0f ? 1.0f : (1.0f+upan)) ;

                // apply pan law
                pgain *= params.centerPanLaw + (fabsf(upan) * (1.0f - params.centerPanLaw));
                pgain *= gainfactor;

                if (fabsf(upan - lastpan) > 0.00001f || gainChanged) {
                    float plastgain = channel == destStartChan ? (lastpan >= 0.0f ? (1.0f - lastpan) : 1.0f) : (lastpan >= 0.0f ? 1.0f : (1.0f+lastpan));
                    plastgain *= params.centerPanLaw + (fabsf(lastpan) * (1.0f - params.centerPanLaw));
                    plastgain *= procstate.lastPanGainFactor;

                    tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(i), numSamples, plastgain, pgain);
                } else {
                    tobuffer.addFrom (channel, 0, frombuffer, i, 0, numSamples, pgain);
                }
            }
        }
    }
    else if (destNumChans == 1){
        // sum all into destChan
        int channel = destStartChan;
        for (int srcchan = fromStartChan; srcchan < fromStartChan + params.numChannels && srcchan < fromNumChan && channel < toNumChan; ++srcchan) {
            if (gainChanged)
                tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(srcchan), numSamples, procstate.lastPanGainFactor, gainfactor);
            else
                tobuffer.addFrom(channel, 0, frombuffer, srcchan, 0, numSamples, gainfactor);
        }
    }
    else {
        // straight thru to dests - no panning
        int srcchan = fromStartChan;
        for (int channel = destStartChan; srcchan < fromStartChan + params.numChannels && srcchan < fromNumChan && channel < toNumChan; ++channel, ++srcchan) {
            //int srcchan = channel < mainBusInputChannels ? channel : mainBusInputChannels - 1;
            //int srcchan = chanStartIndex  channel < mainBusInputChannels ? channel : mainBusInputChannels - 1;

            if (gainChanged)
                tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(srcchan), numSamples, procstate.lastPanGainFactor, gainfactor);
            else
                tobuffer.addFrom(channel, 0, frombuffer, srcchan, 0, numSamples, gainfactor);
        }
    }
    
    procstate.lastPanGainFactor = gainfactor;
    procstate.laststereopan[0] = params.panStereo[0];
    procstate.laststereopan[1] = params.panStereo[1];
    for (int pani=0; pani < params.numChannels; ++pani) {
        procstate.lastpan[pani] = params.pan[pani];
    }
}

void ChannelGroup::processMonitor (AudioBuffer<float>& frombuffer, int fromStartChan,
                                   AudioBuffer<float>& tobuffer, int destStartChan, int destNumChans,
                                   int numSamples, float gainfactor, ProcessState * oprocstate)
{

    // apply monitor level

    float targmon = params.monitor * gainfactor;

    int fromNumChan = frombuffer.getNumChannels();
    int toNumChan = tobuffer.getNumChannels();

    auto & procstate = oprocstate != nullptr ? *oprocstate : monProcState;


    bool domondelay = _monitorDelayActive.load();
    int mondelayfade = 0;

    auto * usefrombuffer = &frombuffer;
    auto useFromStartChan = fromStartChan;
    auto useFromNumChan = fromNumChan;

    if (domondelay || _monitorDelayLastActive != domondelay) {
        const SpinLock::ScopedTryLockType lock(_monitorDelayLock);
        if (lock.isLocked() && numSamples <= delayWorkBuffer.getNumSamples()) {

            // transition between delayed and not
            if (_monitorDelayLastActive != domondelay) {
                if (domondelay) {
                    monitorDelayLine->reset();
                    mondelayfade = 1; // fade in
                }
                else {
                    mondelayfade = -1; // fade out
                }
            }

            if (domondelay) {
                if (_monitorDelayTimeChanged.load() && !_monitorDelayTimeChanging) {
                    _monitorDelayTimeChanged = false;
                    mondelayfade = -1.0f; // fade out
                    _monitorDelayTimeChanging = true;
                }
                else if (_monitorDelayTimeChanging) {
                    // already faded out, now apply new delay time
                    _monitorDelayTimeChanging = false;
                    monitorDelayLine->setDelay(_monitorDelayTimeSamples);
                    mondelayfade = 1; // fade in
                }
            }

            if ((domondelay || mondelayfade != 0)) {
                // should match dest num channels, but we need to make sure of it
                if (params.numChannels == _monitorDelayChans) {
                    auto delayinoutBlock = dsp::AudioBlock<float>(delayWorkBuffer).getSubsetChannelBlock(0, (size_t)params.numChannels).getSubBlock(0, numSamples);

                    // apply it going in
                    for (int srcchan = fromStartChan, chan = 0; chan < delayWorkBuffer.getNumChannels() && srcchan < fromStartChan + params.numChannels && srcchan < fromNumChan; ++srcchan, ++chan) {
                        if (mondelayfade != 0) {
                            delayWorkBuffer.copyFromWithRamp(chan, 0, frombuffer.getReadPointer(srcchan), numSamples,
                                mondelayfade > 0 ? 0.0f : 1.0f, mondelayfade > 0 ? 1.0f : 0.0f);
                            //tobuffer.applyGainRamp(0, numSamples, mondelayfade > 0 ? 0.0f : 1.0f, mondelayfade > 0 ? 1.0f : 0.0f);
                        }
                        else {
                            delayWorkBuffer.copyFrom(chan, 0, frombuffer.getReadPointer(srcchan), numSamples);
                        }
                    }

                    monitorDelayLine->process(dsp::ProcessContextReplacing<float>(delayinoutBlock));

                    // apply it coming out
                    for (int chan = 0; chan < params.numChannels && chan < delayWorkBuffer.getNumChannels(); ++chan) {
                        if (mondelayfade != 0) {
                            delayWorkBuffer.applyGainRamp(chan, 0, numSamples, mondelayfade > 0 ? 0.0f : 1.0f, mondelayfade > 0 ? 1.0f : 0.0f);
                        }
                    }

                    usefrombuffer = &delayWorkBuffer;
                    useFromStartChan = 0;
                    useFromNumChan = jmin(params.numChannels, delayWorkBuffer.getNumChannels());
                }
            }

            _monitorDelayLastActive = domondelay;

            
        }
    }

    if (useFromNumChan > 0 && destNumChans == 2) {
        //tobuffer.clear(0, numSamples);

        for (int channel = destStartChan; channel < destStartChan + destNumChans && channel < toNumChan; ++channel) {
            int pani = 0;
            for (int i=useFromStartChan; i < useFromStartChan + params.numChannels && i < useFromNumChan; ++i, ++pani) {
                const float upan = (params.numChannels != 2 ? params.pan[pani] : i==useFromStartChan ? params.panStereo[0] : params.panStereo[1]);
                const float lastpan = (params.numChannels != 2 ? procstate.lastpan[pani] : i==useFromStartChan ? procstate.laststereopan[0] : procstate.laststereopan[1]);

                // -1 is left, 1 is right
                float pgain = channel == destStartChan ? (upan >= 0.0f ? (1.0f - upan) : 1.0f) : (upan >= 0.0f ? 1.0f : (1.0f+upan)) ;

                // apply pan law
                pgain *= params.centerPanLaw + (fabsf(upan) * (1.0f - params.centerPanLaw));
                pgain *= targmon;

                if (fabsf(upan - lastpan) > 0.00001f || fabsf(procstate.lastlevel - targmon) > 0.00001f) {
                    float plastgain = channel == destStartChan ? (lastpan >= 0.0f ? (1.0f - lastpan) : 1.0f) : (lastpan >= 0.0f ? 1.0f : (1.0f+lastpan));
                    plastgain *= params.centerPanLaw + (fabsf(lastpan) * (1.0f - params.centerPanLaw));
                    plastgain *= procstate.lastlevel;

                    tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(i), numSamples, plastgain, pgain);
                } else {
                    tobuffer.addFrom (channel, 0, *usefrombuffer, i, 0, numSamples, pgain);
                }
            }
        }
    }
    else if (useFromNumChan > 0 && destNumChans == 1){
        // sum all into destChan
        int channel = destStartChan;
        for (int srcchan = useFromStartChan; srcchan < useFromStartChan + params.numChannels && srcchan < useFromNumChan && channel < toNumChan; ++srcchan) {

            tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(srcchan), numSamples, procstate.lastlevel, targmon);

        }
    }
    else if (useFromNumChan > 0){
        // straight thru to dests - no panning
        int srcchan = useFromStartChan;
        for (int channel = destStartChan; srcchan < useFromStartChan + params.numChannels && srcchan < useFromNumChan && channel < toNumChan; ++channel, ++srcchan) {
//        for (int channel = destStartChan + chanStartIndex; channel < destStartChan + destNumChans && srcchan < chanStartIndex + numChannels && srcchan < fromNumChan && channel < toNumChan; ++channel, ++srcchan) {
            //int srcchan = channel < mainBusInputChannels ? channel : mainBusInputChannels - 1;
            //int srcchan = chanStartIndex  channel < mainBusInputChannels ? channel : mainBusInputChannels - 1;

            tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(srcchan), numSamples, procstate.lastlevel, targmon);
        }
    }

    procstate.laststereopan[0] = params.panStereo[0];
    procstate.laststereopan[1] = params.panStereo[1];
    for (int pani=0; pani < params.numChannels; ++pani) {
        procstate.lastpan[pani] = params.pan[pani];
    }

    procstate.lastlevel = targmon;

}

String ChannelGroupParams::getValueTreeKey() const
{
    return channelGroupStateKey;
}

ValueTree ChannelGroupParams::getValueTree() const
{
    ValueTree channelGroupTree(channelGroupStateKey);

    channelGroupTree.setProperty(gainKey, gain, nullptr);
    channelGroupTree.setProperty(channelStartIndexKey, chanStartIndex, nullptr);
    channelGroupTree.setProperty(numChannelsKey, numChannels, nullptr);
    channelGroupTree.setProperty(mutedKey, muted, nullptr);

    channelGroupTree.setProperty(peerPan1Key, panStereo[0], nullptr);
    channelGroupTree.setProperty(peerPan2Key, panStereo[1], nullptr);
    channelGroupTree.setProperty(peerPanHalfWidthKey, panStereoHalfWidth, nullptr);
    channelGroupTree.setProperty(monitorLevelKey, monitor, nullptr);

    channelGroupTree.setProperty(monDestStartKey, monDestStartIndex, nullptr);
    channelGroupTree.setProperty(monDestChannelsKey, monDestChannels, nullptr);
    channelGroupTree.setProperty(panDestStartKey, panDestStartIndex, nullptr);
    channelGroupTree.setProperty(panDestChannelsKey, panDestChannels, nullptr);


    channelGroupTree.setProperty(sendMainMixKey, sendMainMix, nullptr);
    channelGroupTree.setProperty(invertPolarityKey, invertPolarity, nullptr);

    channelGroupTree.setProperty(nameKey, name, nullptr);

    ValueTree panListTree(stereoPanListKey);
    for (int i=0; i < numChannels && i < MAX_CHANNELS; ++i) {
        ValueTree panner(panStateKey);
        panner.setProperty(panAttrKey, pan[i], nullptr);
        panListTree.appendChild(panner, nullptr);
    }

    channelGroupTree.appendChild(panListTree, nullptr);

    channelGroupTree.appendChild(monitorDelayParams.getValueTree(monDelayStateKey), nullptr);

    return channelGroupTree;
}

void ChannelGroupParams::setFromValueTree(const ValueTree & channelGroupTree)
{
    gain = channelGroupTree.getProperty(gainKey, gain);
    chanStartIndex = channelGroupTree.getProperty(channelStartIndexKey, chanStartIndex);
    numChannels = channelGroupTree.getProperty(numChannelsKey, numChannels);
    muted = channelGroupTree.getProperty(mutedKey, muted);
    //pan = channelGroupTree.getProperty(peerMonoPanKey, pan);
    panStereo[0] = channelGroupTree.getProperty(peerPan1Key, panStereo[0]);
    panStereo[1] = channelGroupTree.getProperty(peerPan2Key, panStereo[1]);
    panStereoHalfWidth = channelGroupTree.getProperty(peerPanHalfWidthKey, (panStereo[1] - panStereo[0]) * 0.5f);
    monitor = channelGroupTree.getProperty(monitorLevelKey, monitor);

    panDestStartIndex = channelGroupTree.getProperty(panDestStartKey, panDestStartIndex);
    panDestChannels = channelGroupTree.getProperty(panDestChannelsKey, panDestChannels);

    monDestStartIndex = channelGroupTree.getProperty(monDestStartKey, monDestStartIndex);
    monDestChannels = channelGroupTree.getProperty(monDestChannelsKey, monDestChannels);

    sendMainMix = channelGroupTree.getProperty(sendMainMixKey, sendMainMix);
    invertPolarity = channelGroupTree.getProperty(invertPolarityKey, invertPolarity);

    name = channelGroupTree.getProperty(nameKey, name);

    ValueTree panListTree = channelGroupTree.getChildWithName(stereoPanListKey);
    if (panListTree.isValid()) {

        int i=0;
        for (auto panner : panListTree) {
            if (panner.isValid() && i < MAX_CHANNELS) {
                pan[i] = panner.getProperty(panAttrKey, pan[i]);
            }

            ++i;
        }
    }

    ValueTree mondelayTree = channelGroupTree.getChildWithName(monDelayStateKey);
    if (mondelayTree.isValid()) {
        monitorDelayParams.setFromValueTree(mondelayTree);
    }
}

ValueTree ChannelGroupParams::getChannelLayoutValueTree()
{
    ValueTree channelGroupTree(layoutGroupsKey);

    channelGroupTree.setProperty(channelStartIndexKey, chanStartIndex, nullptr);
    channelGroupTree.setProperty(numChannelsKey, numChannels, nullptr);
    channelGroupTree.setProperty(nameKey, name, nullptr);
    if (isMetronome)
        channelGroupTree.setProperty("isMetronome", true, nullptr);
    channelGroupTree.setProperty(peerPan1Key, panStereo[0], nullptr);
    channelGroupTree.setProperty(peerPan2Key, panStereo[1], nullptr);
    channelGroupTree.setProperty(peerPanHalfWidthKey, panStereoHalfWidth, nullptr);

    ValueTree panListTree(stereoPanListKey);
    for (int i=0; i < numChannels && i < MAX_CHANNELS; ++i) {
        ValueTree panner(panStateKey);
        panner.setProperty(panAttrKey, pan[i], nullptr);
        panListTree.appendChild(panner, nullptr);
    }
    channelGroupTree.appendChild(panListTree, nullptr);

    return channelGroupTree;
}

void ChannelGroupParams::setFromChannelLayoutValueTree(const ValueTree & layoutval)
{
    chanStartIndex = layoutval.getProperty(channelStartIndexKey, chanStartIndex);
    numChannels = layoutval.getProperty(numChannelsKey, numChannels);
    name = layoutval.getProperty(nameKey, name);
    if (layoutval.hasProperty("isMetronome"))
        isMetronome = (bool) layoutval.getProperty("isMetronome", false);
    else
        isMetronome = name.equalsIgnoreCase("Metronome") || name == TRANS("Metronome");
    panStereo[0] = layoutval.getProperty(peerPan1Key, panStereo[0]);
    panStereo[1] = layoutval.getProperty(peerPan2Key, panStereo[1]);
    panStereoHalfWidth = (panStereo[1] - panStereo[0]) * 0.5f;

    ValueTree panListTree = layoutval.getChildWithName(stereoPanListKey);
    if (panListTree.isValid()) {
        int i=0;
        for (auto panner : panListTree) {
            if (panner.isValid() && i < MAX_CHANNELS) {
                pan[i] = panner.getProperty(panAttrKey, pan[i]);
            }
            ++i;
        }
    }
}



void ChannelGroup::commitAllParams()
{
    commitMonitorDelayParams();
}

void ChannelGroup::commitMonitorDelayParams()
{
    const SpinLock::ScopedLockType lock(_monitorDelayLock);
    setMonitoringDelayTimeMs(params.monitorDelayParams.delayTimeMs);
    setMonitoringDelayEnabled(params.monitorDelayParams.enabled, params.numChannels);
}
