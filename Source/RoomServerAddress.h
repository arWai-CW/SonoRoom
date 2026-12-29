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
            if (host.isEmpty())
                return {};
            const auto formattedHost = host.containsChar(':') ? ("[" + host + "]") : host;
            return port == defaultPort ? formattedHost : formattedHost + ":" + juce::String(port);
        }
    };

    inline Address parse(juce::String address)
    {
        address = address.trim();
        if (address.isEmpty())
            return {};

        if (address.startsWithChar('[')) {
            const auto closeBracket = address.indexOfChar(']');
            if (closeBracket <= 1)
                return {};
            const auto host = address.substring(1, closeBracket).trim();
            if (host.isEmpty() || !host.containsChar(':')
                || !host.containsOnly("0123456789abcdefABCDEF:."))
                return {};

            const auto rest = address.substring(closeBracket + 1).trim();
            if (rest.isEmpty())
                return { host, defaultPort };
            if (!rest.startsWithChar(':'))
                return {};

            const auto port = rest.substring(1).trim();
            if (port.isEmpty() || port.length() > 5 || !port.containsOnly("0123456789"))
                return {};
            const auto number = port.getIntValue();
            return number > 0 && number <= 65535 ? Address { host, number } : Address {};
        }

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
