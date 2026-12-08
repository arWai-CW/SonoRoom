/*
 * RoomNetQos.h
 *
 * SonoRoom UDP QoS helper: marks sockets with DSCP EF (Expedited Forwarding)
 * so that low-latency audio packets get priority treatment on networks whose
 * routers honor DiffServ. Pure C++17, no JUCE dependency.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#if defined(_WIN32) || defined(_WIN64)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

namespace sonoroom {

// DSCP EF (Expedited Forwarding), RFC 3246: decimal 46.
constexpr int kDscpEf = 46;
// Full TOS byte: DSCP value occupies the upper 6 bits. 46 << 2 = 0xB8 (184).
constexpr int kTosDscpEf = kDscpEf << 2; // 0xB8 (184)

// Mark the socket with DSCP EF for low-latency audio traffic.
// Sets IP_TOS for IPv4 and, on dual-stack / IPv6-capable platforms,
// IPV6_TCLASS for IPv6. Returns false immediately for invalid fds.
// Failure to set the option (e.g. missing permission) is non-fatal:
// the function reports false but audio streaming can proceed untagged.
inline bool applyLowLatencyDscp(int socketFd) noexcept {
    if (socketFd < 0) {
        return false;
    }

    bool ok = true;

#if defined(_WIN32) || defined(_WIN64)
    {
        const int tos = kTosDscpEf;
        if (setsockopt(socketFd, IPPROTO_IP, IP_TOS,
                       reinterpret_cast<const char*>(&tos), sizeof(tos)) != 0) {
            ok = false;
        }
    }
#else
    {
        const int tos = kTosDscpEf;
        if (setsockopt(socketFd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) != 0) {
            ok = false;
        }
    }
#endif

#if defined(IPV6_TCLASS) && (defined(__APPLE__) || defined(__linux__) || defined(__FreeBSD__) || defined(__unix__))
    {
        // On macOS/Linux IPV6_V6ONLY dual-stack sockets share the IPv4 TOS
        // field only sometimes; mark the traffic class explicitly. Errors
        // here are expected on pure-IPv4 sockets, so they do not affect `ok`.
        const int tclass = kTosDscpEf;
        setsockopt(socketFd, IPPROTO_IPV6, IPV6_TCLASS, &tclass, sizeof(tclass));
    }
#endif

    return ok;
}

} // namespace sonoroom
