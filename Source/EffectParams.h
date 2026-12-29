// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2021 Jesse Chappell


#pragma once

#include "JuceHeader.h"

namespace SonoAudio {

struct DelayParams
{
    ValueTree getValueTree(const String & stateKey) const;
    void setFromValueTree(const ValueTree & val);

    bool enabled = false;
    float delayTimeMs = 0.0f;
};


}
