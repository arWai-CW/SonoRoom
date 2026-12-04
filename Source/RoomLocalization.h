// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <juce_core/juce_core.h>

namespace RoomLocalization
{
inline juce::String resourceLocale(const juce::String& locale, const juce::String& userRegion = {})
{
    const auto normalized = locale.toLowerCase().replaceCharacter('_', '-');
    const auto parts = juce::StringArray::fromTokens(normalized, "-", {});
    if (parts[0] != "zh")
        return locale;

    if (parts.contains("hant"))
        return "zh-hant";
    if (parts.contains("hans"))
        return "zh-hans";

    const auto region = parts.size() > 1 ? parts[1] : userRegion.toLowerCase();
    return region == "tw" || region == "hk" || region == "mo" ? "zh-hant" : "zh-hans";
}
}
