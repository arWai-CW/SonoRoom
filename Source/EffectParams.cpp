// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2021 Jesse Chappell


#include "EffectParams.h"

using namespace SonoAudio;

static String delayEnabledKey("enabled");
static String delayTimeMsKey("delaytimems");

ValueTree DelayParams::getValueTree(const String & stateKey) const
{
    ValueTree item(stateKey);

    item.setProperty(delayEnabledKey, enabled, nullptr);
    item.setProperty(delayTimeMsKey, delayTimeMs, nullptr);

    return item;
}

void DelayParams::setFromValueTree(const ValueTree & item)
{
    enabled = item.getProperty(delayEnabledKey, enabled);
    delayTimeMs = item.getProperty(delayTimeMsKey, delayTimeMs);
}
