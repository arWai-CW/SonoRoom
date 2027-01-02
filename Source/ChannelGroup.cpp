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
    numchans = jlimit(0, MAX_CHANNELS, numchans);
    if (enabled && numchans > 0) {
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
    } else {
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

void ChannelGroup::processBlock(AudioBuffer<float>& frombuffer, AudioBuffer<float>& tobuffer, int destStartChan,
                                int destNumChans, int numSamples, float gainfactor, ProcessState* oprocstate)
{
    // called from audio thread context

    auto& procstate = oprocstate != nullptr ? *oprocstate : mainProcState;

    const int chstart = params.chanStartIndex;
    const int numchan = params.numChannels;
    const int frombufNumChan = frombuffer.getNumChannels();
    const int tobufNumChan = tobuffer.getNumChannels();
    // apply input gain

    float dogain = (params.muted ? 0.0f : params.gain) * gainfactor;
    //dogain = 0.0f;

    dogain *= params.invertPolarity ? -1.0f : 1.0f;

    if (numSamples > 0 && chstart >= 0 && chstart < frombufNumChan && numchan > 0) {
        const int maxSrcCount = jmin(numchan, frombufNumChan - chstart);
        const bool steadyZeroGain = procstate.lastlevel == 0.0f && dogain == 0.0f;
        if (&frombuffer == &tobuffer) {
            // inplace, just apply gain, ignore destchans
            if (steadyZeroGain) {
                // Already at zero gain: clear instead of a per-sample gain ramp.
                for (int offset = 0; offset < maxSrcCount; ++offset) {
                    const int i = chstart + offset;
                    tobuffer.clear(i, 0, numSamples);
                }
            } else {
                for (int offset = 0; offset < maxSrcCount; ++offset) {
                    const int i = chstart + offset;
                    tobuffer.applyGainRamp(i, 0, numSamples, procstate.lastlevel, dogain);
                }
            }
        } else if (destStartChan >= 0 && destStartChan < tobufNumChan && destNumChans > 0) {
            const int maxDestCount = jmin(destNumChans, tobufNumChan - destStartChan);
            const int count = jmin(maxSrcCount, maxDestCount);
            if (!steadyZeroGain) {
                for (int offset = 0; offset < count; ++offset) {
                    const int i = chstart + offset;
                    const int desti = destStartChan + offset;
                    tobuffer.addFromWithRamp(desti, 0, frombuffer.getReadPointer(i), numSamples, procstate.lastlevel,
                                             dogain);
                }
            }
        }
    }

    procstate.lastlevel = dogain;
}

void ChannelGroup::processPan(AudioBuffer<float>& frombuffer, int fromStartChan, AudioBuffer<float>& tobuffer,
                              int destStartChan, int destNumChans, int numSamples, float gainfactor,
                              ProcessState* oprocstate)
{
    const int fromNumChan = frombuffer.getNumChannels();
    const int toNumChan = tobuffer.getNumChannels();

    if (fromNumChan <= 0)
        return;

    auto& procstate = oprocstate != nullptr ? *oprocstate : mainProcState;

    const int safeNumChans = jlimit(0, MAX_CHANNELS, params.numChannels);
    const int srcCount = (numSamples > 0 && fromStartChan >= 0 && fromStartChan < fromNumChan && safeNumChans > 0)
                             ? jmin(safeNumChans, fromNumChan - fromStartChan)
                             : 0;
    const bool destValid = (destStartChan >= 0 && destStartChan < toNumChan && destNumChans > 0);

    const bool gainChanged = fabsf(gainfactor - procstate.lastPanGainFactor) > 0.00001f;

    if (srcCount > 0 && destValid) {
        if (destNumChans == 2) {
            const int destCount = jmin(destNumChans, toNumChan - destStartChan);

            for (int d = 0; d < destCount; ++d) {
                const int channel = destStartChan + d;
                for (int pani = 0; pani < srcCount; ++pani) {
                    const int i = fromStartChan + pani;
                    const float upan = (safeNumChans != 2 ? params.pan[pani]
                                        : pani == 0       ? params.panStereo[0]
                                                          : params.panStereo[1]);
                    const float lastpan = (safeNumChans != 2 ? procstate.lastpan[pani]
                                           : pani == 0       ? procstate.laststereopan[0]
                                                             : procstate.laststereopan[1]);

                    // -1 is left, 1 is right
                    float pgain =
                        d == 0 ? (upan >= 0.0f ? (1.0f - upan) : 1.0f) : (upan >= 0.0f ? 1.0f : (1.0f + upan));

                    // apply pan law
                    pgain *= params.centerPanLaw + (fabsf(upan) * (1.0f - params.centerPanLaw));
                    pgain *= gainfactor;

                    if (fabsf(upan - lastpan) > 0.00001f || gainChanged) {
                        float plastgain = d == 0 ? (lastpan >= 0.0f ? (1.0f - lastpan) : 1.0f)
                                                 : (lastpan >= 0.0f ? 1.0f : (1.0f + lastpan));
                        plastgain *= params.centerPanLaw + (fabsf(lastpan) * (1.0f - params.centerPanLaw));
                        plastgain *= procstate.lastPanGainFactor;

                        tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(i), numSamples, plastgain,
                                                 pgain);
                    } else {
                        tobuffer.addFrom(channel, 0, frombuffer, i, 0, numSamples, pgain);
                    }
                }
            }
        } else if (destNumChans == 1) {
            // sum all into destChan
            const int channel = destStartChan;
            for (int offset = 0; offset < srcCount; ++offset) {
                const int srcchan = fromStartChan + offset;
                if (gainChanged)
                    tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(srcchan), numSamples,
                                             procstate.lastPanGainFactor, gainfactor);
                else
                    tobuffer.addFrom(channel, 0, frombuffer, srcchan, 0, numSamples, gainfactor);
            }
        } else {
            // straight thru to dests - no panning
            const int count = jmin(srcCount, toNumChan - destStartChan);
            for (int offset = 0; offset < count; ++offset) {
                const int srcchan = fromStartChan + offset;
                const int channel = destStartChan + offset;

                if (gainChanged)
                    tobuffer.addFromWithRamp(channel, 0, frombuffer.getReadPointer(srcchan), numSamples,
                                             procstate.lastPanGainFactor, gainfactor);
                else
                    tobuffer.addFrom(channel, 0, frombuffer, srcchan, 0, numSamples, gainfactor);
            }
        }
    }

    procstate.lastPanGainFactor = gainfactor;
    procstate.laststereopan[0] = params.panStereo[0];
    procstate.laststereopan[1] = params.panStereo[1];
    for (int pani = 0; pani < safeNumChans; ++pani) {
        procstate.lastpan[pani] = params.pan[pani];
    }
}

void ChannelGroup::processMonitor(AudioBuffer<float>& frombuffer, int fromStartChan, AudioBuffer<float>& tobuffer,
                                  int destStartChan, int destNumChans, int numSamples, float gainfactor,
                                  ProcessState* oprocstate)
{

    // apply monitor level

    float targmon = params.monitor * gainfactor;

    const int fromNumChan = frombuffer.getNumChannels();
    const int toNumChan = tobuffer.getNumChannels();
    const int safeNumChans = jlimit(0, MAX_CHANNELS, params.numChannels);

    auto& procstate = oprocstate != nullptr ? *oprocstate : monProcState;

    bool domondelay = _monitorDelayActive.load();
    int mondelayfade = 0;

    auto* usefrombuffer = &frombuffer;
    auto useFromStartChan = fromStartChan;
    auto useFromNumChan = fromNumChan;

    if (domondelay || _monitorDelayLastActive != domondelay) {
        const SpinLock::ScopedTryLockType lock(_monitorDelayLock);
        if (lock.isLocked() && numSamples > 0 && numSamples <= delayWorkBuffer.getNumSamples()) {

            // transition between delayed and not
            if (_monitorDelayLastActive != domondelay) {
                if (domondelay) {
                    monitorDelayLine->reset();
                    mondelayfade = 1; // fade in
                } else {
                    mondelayfade = -1; // fade out
                }
            }

            if (domondelay) {
                if (_monitorDelayTimeChanged.load() && !_monitorDelayTimeChanging) {
                    _monitorDelayTimeChanged = false;
                    mondelayfade = -1; // fade out
                    _monitorDelayTimeChanging = true;
                } else if (_monitorDelayTimeChanging) {
                    // already faded out, now apply new delay time
                    _monitorDelayTimeChanging = false;
                    monitorDelayLine->setDelay(_monitorDelayTimeSamples);
                    mondelayfade = 1; // fade in
                }
            }

            if ((domondelay || mondelayfade != 0)) {
                // should match dest num channels, but we need to make sure of it
                if (safeNumChans > 0 && safeNumChans == _monitorDelayChans &&
                    safeNumChans <= delayWorkBuffer.getNumChannels()) {
                    auto delayinoutBlock = dsp::AudioBlock<float>(delayWorkBuffer)
                                               .getSubsetChannelBlock(0, (size_t)safeNumChans)
                                               .getSubBlock(0, (size_t)numSamples);

                    // apply it going in
                    const int delayCopyChans = (fromStartChan >= 0 && fromStartChan < fromNumChan)
                                                   ? jmin(safeNumChans, fromNumChan - fromStartChan)
                                                   : 0;
                    for (int chan = 0; chan < delayCopyChans; ++chan) {
                        const int srcchan = fromStartChan + chan;
                        if (mondelayfade != 0) {
                            delayWorkBuffer.copyFromWithRamp(chan, 0, frombuffer.getReadPointer(srcchan), numSamples,
                                                             mondelayfade > 0 ? 0.0f : 1.0f,
                                                             mondelayfade > 0 ? 1.0f : 0.0f);
                        } else {
                            delayWorkBuffer.copyFrom(chan, 0, frombuffer.getReadPointer(srcchan), numSamples);
                        }
                    }
                    for (int chan = delayCopyChans; chan < safeNumChans; ++chan) {
                        delayWorkBuffer.clear(chan, 0, numSamples);
                    }

                    monitorDelayLine->process(dsp::ProcessContextReplacing<float>(delayinoutBlock));

                    // apply it coming out
                    for (int chan = 0; chan < safeNumChans; ++chan) {
                        if (mondelayfade != 0) {
                            delayWorkBuffer.applyGainRamp(chan, 0, numSamples, mondelayfade > 0 ? 0.0f : 1.0f,
                                                          mondelayfade > 0 ? 1.0f : 0.0f);
                        }
                    }

                    usefrombuffer = &delayWorkBuffer;
                    useFromStartChan = 0;
                    useFromNumChan = safeNumChans;
                }
            }

            _monitorDelayLastActive = domondelay;
        }
    }

    const int useSrcCount =
        (numSamples > 0 && useFromStartChan >= 0 && useFromStartChan < useFromNumChan && safeNumChans > 0)
            ? jmin(safeNumChans, useFromNumChan - useFromStartChan)
            : 0;
    const bool destValid = (destStartChan >= 0 && destStartChan < toNumChan && destNumChans > 0);

    if (useSrcCount > 0 && destValid) {
        if (destNumChans == 2) {
            const int destCount = jmin(destNumChans, toNumChan - destStartChan);

            for (int d = 0; d < destCount; ++d) {
                const int channel = destStartChan + d;
                for (int pani = 0; pani < useSrcCount; ++pani) {
                    const int i = useFromStartChan + pani;
                    const float upan = (safeNumChans != 2 ? params.pan[pani]
                                        : pani == 0       ? params.panStereo[0]
                                                          : params.panStereo[1]);
                    const float lastpan = (safeNumChans != 2 ? procstate.lastpan[pani]
                                           : pani == 0       ? procstate.laststereopan[0]
                                                             : procstate.laststereopan[1]);

                    // -1 is left, 1 is right
                    float pgain =
                        d == 0 ? (upan >= 0.0f ? (1.0f - upan) : 1.0f) : (upan >= 0.0f ? 1.0f : (1.0f + upan));

                    // apply pan law
                    pgain *= params.centerPanLaw + (fabsf(upan) * (1.0f - params.centerPanLaw));
                    pgain *= targmon;

                    if (fabsf(upan - lastpan) > 0.00001f || fabsf(procstate.lastlevel - targmon) > 0.00001f) {
                        float plastgain = d == 0 ? (lastpan >= 0.0f ? (1.0f - lastpan) : 1.0f)
                                                 : (lastpan >= 0.0f ? 1.0f : (1.0f + lastpan));
                        plastgain *= params.centerPanLaw + (fabsf(lastpan) * (1.0f - params.centerPanLaw));
                        plastgain *= procstate.lastlevel;

                        tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(i), numSamples, plastgain,
                                                 pgain);
                    } else {
                        tobuffer.addFrom(channel, 0, *usefrombuffer, i, 0, numSamples, pgain);
                    }
                }
            }
        } else if (destNumChans == 1) {
            // sum all into destChan
            const int channel = destStartChan;
            for (int offset = 0; offset < useSrcCount; ++offset) {
                const int srcchan = useFromStartChan + offset;
                tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(srcchan), numSamples,
                                         procstate.lastlevel, targmon);
            }
        } else {
            // straight thru to dests - no panning
            const int count = jmin(useSrcCount, toNumChan - destStartChan);
            for (int offset = 0; offset < count; ++offset) {
                const int srcchan = useFromStartChan + offset;
                const int channel = destStartChan + offset;
                tobuffer.addFromWithRamp(channel, 0, usefrombuffer->getReadPointer(srcchan), numSamples,
                                         procstate.lastlevel, targmon);
            }
        }
    }

    procstate.laststereopan[0] = params.panStereo[0];
    procstate.laststereopan[1] = params.panStereo[1];
    for (int pani = 0; pani < safeNumChans; ++pani) {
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

void ChannelGroupParams::clampChannelBounds()
{
    chanStartIndex = jlimit(0, MAX_CHANNELS - 1, chanStartIndex);
    numChannels = jlimit(0, MAX_CHANNELS - chanStartIndex, numChannels);
    panDestStartIndex = jlimit(0, MAX_CHANNELS - 1, panDestStartIndex);
    panDestChannels = jlimit(0, MAX_CHANNELS - panDestStartIndex, panDestChannels);
    monDestStartIndex = jlimit(0, MAX_CHANNELS - 1, monDestStartIndex);
    monDestChannels = jlimit(0, MAX_CHANNELS - monDestStartIndex, monDestChannels);
}

void ChannelGroupParams::setFromValueTree(const ValueTree& channelGroupTree)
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
        int i = 0;
        for (auto panner : panListTree) {
            if (i >= MAX_CHANNELS)
                break;
            if (panner.isValid()) {
                pan[i] = panner.getProperty(panAttrKey, pan[i]);
            }

            ++i;
        }
    }

    ValueTree mondelayTree = channelGroupTree.getChildWithName(monDelayStateKey);
    if (mondelayTree.isValid()) {
        monitorDelayParams.setFromValueTree(mondelayTree);
    }

    clampChannelBounds();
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

void ChannelGroupParams::setFromChannelLayoutValueTree(const ValueTree& layoutval)
{
    chanStartIndex = layoutval.getProperty(channelStartIndexKey, chanStartIndex);
    numChannels = layoutval.getProperty(numChannelsKey, numChannels);
    name = layoutval.getProperty(nameKey, name);
    if (layoutval.hasProperty("isMetronome"))
        isMetronome = (bool)layoutval.getProperty("isMetronome", false);
    else
        isMetronome = name.equalsIgnoreCase("Metronome") || name == TRANS("Metronome");
    panStereo[0] = layoutval.getProperty(peerPan1Key, panStereo[0]);
    panStereo[1] = layoutval.getProperty(peerPan2Key, panStereo[1]);
    panStereoHalfWidth = (panStereo[1] - panStereo[0]) * 0.5f;

    ValueTree panListTree = layoutval.getChildWithName(stereoPanListKey);
    if (panListTree.isValid()) {
        int i = 0;
        for (auto panner : panListTree) {
            if (i >= MAX_CHANNELS)
                break;
            if (panner.isValid()) {
                pan[i] = panner.getProperty(panAttrKey, pan[i]);
            }
            ++i;
        }
    }

    clampChannelBounds();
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
