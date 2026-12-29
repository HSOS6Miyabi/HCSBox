// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/DnsListenerPair.h"
#include <memory>
#include <iostream>

struct Lease
{
    int& Active;
    explicit Lease(int& active) : Active(active) { ++Active; }
    ~Lease() { --Active; }
};

int main()
{
    using NanaBox::AllocateDnsListenerPair;
    using NanaBox::DnsListenerBindError;
    int active = 0, calls = 0;
    {
        auto pair = AllocateDnsListenerPair(true, [&]()
        {
            if (active != 0) throw std::logic_error("previous lease not released");
            auto tcp = std::make_unique<Lease>(active);
            if (++calls == 1) throw DnsListenerBindError(true, true, 10048);
            auto udp = std::make_unique<Lease>(active);
            return std::make_pair(std::move(tcp), std::move(udp));
        });
        if (!pair.first || !pair.second || active != 2 || calls != 2) return 1;
    }
    if (active != 0) return 2;
    auto rejects = [&](bool ephemeral, bool udp, bool conflict, int osError, int expectedCalls)
    {
        calls = 0;
        try
        {
            AllocateDnsListenerPair(ephemeral, [&]() -> std::unique_ptr<Lease>
            {
                if (active != 0) throw std::logic_error("previous lease not released");
                auto lease = std::make_unique<Lease>(active);
                ++calls;
                throw DnsListenerBindError(udp, conflict, osError);
            });
        }
        catch (DnsListenerBindError const& error)
        {
            std::string const message=error.what();
            return calls==expectedCalls && active==0 && error.ErrorCode==osError &&
                error.Udp==udp && error.AddressInUse==conflict &&
                message.find(udp ? "UDP" : "TCP") != std::string::npos &&
                message.find(std::to_string(osError)) != std::string::npos;
        }
        return false;
    };
    if (!rejects(true, true, true, 10048, 8)) return 3;
    if (!rejects(false, true, true, 10048, 1)) return 4;
    if (!rejects(true, true, false, 10013, 1)) return 5;
    if (!rejects(true, false, true, 10048, 1)) return 6;
    calls = 0;
    try
    {
        AllocateDnsListenerPair(true, [&]() -> int
        { ++calls; throw std::logic_error("unexpected failure"); });
        return 7;
    }
    catch (std::logic_error const&) { if (calls != 1) return 8; }
    std::cout << "DNS listener allocation policy: PASS\n";
}
