#pragma once

#include <juce_core/juce_core.h>

namespace RoomServerAddress
{
    inline constexpr int defaultPort = 10998;

    struct Address
    {
        juce::String host;
        int port = defaultPort;

        explicit operator bool() const { return host.isNotEmpty(); }

        juce::String toString() const
        {
            return host.isEmpty() || port == defaultPort ? host : host + ":" + juce::String(port);
        }
    };

    inline Address parse(juce::String address)
    {
        address = address.trim();
        const auto colon = address.indexOfChar(':');
        const auto host = colon < 0 ? address : address.substring(0, colon).trim();
        if (host.isEmpty() || !host.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-"))
            return {};
        if (colon < 0)
            return { host, defaultPort };

        const auto port = address.substring(colon + 1).trim();
        if (port.isEmpty() || port.length() > 5 || !port.containsOnly("0123456789"))
            return {};
        const auto number = port.getIntValue();
        return number > 0 && number <= 65535 ? Address { host, number } : Address {};
    }
}
