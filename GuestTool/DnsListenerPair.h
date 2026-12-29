// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <stdexcept>
#include <string>

namespace NanaBox
{
    class DnsListenerBindError : public std::runtime_error
    {
    public:
        bool const Udp, AddressInUse;
        int const ErrorCode;
        DnsListenerBindError(bool udp, bool addressInUse, int code)
            : std::runtime_error(std::string("Cannot bind loopback DNS listener (") +
                (udp ? "UDP" : "TCP") + ", OS error " + std::to_string(code) + ")"),
                Udp(udp), AddressInUse(addressInUse), ErrorCode(code) {}
    };

    // Only the ephemeral self-test may discard a TCP-assigned port that
    // conflicts with UDP. An attempt owns both sockets locally; unwinding
    // releases a failed pair before selecting a new TCP port. Fixed-port
    // production and all other failures are not retried.
    template<class Attempt>
    auto AllocateDnsListenerPair(bool ephemeralSelfTest, Attempt attempt)
    {
        constexpr unsigned MaxAttempts = 8;
        for (unsigned count = 1;; ++count)
        {
            try { return attempt(); }
            catch (DnsListenerBindError const& error)
            {
                if (!ephemeralSelfTest || !error.Udp || !error.AddressInUse || count == MaxAttempts)
                    throw;
            }
        }
    }
}
