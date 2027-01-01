// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <JuceHeader.h>

#include <functional>

namespace roomstatus
{

// Lightweight action descriptor kept separate from RoomStatusBanner.h so
// SonobusPluginEditor.h can declare status-banner methods without pulling
// juce::Component / juce::Point references into translation units that include
// JUCE's standalone plugin-client macro headers (where Component/Point are
// macro-defined on macOS/Windows).
struct Action {
    juce::String label;
    std::function<void()> callback;

    bool isValid() const noexcept { return label.isNotEmpty() && static_cast<bool>(callback); }
};

} // namespace roomstatus
