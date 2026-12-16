#pragma once
// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Include before Windows.h (or build this translation unit without pch).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <filesystem>
#include <functional>
#include <string>
#include "HostNatDhcpSettings.h"
#include "HostDhcpLeaseEvidence.h"
namespace NanaBox::HostNatDhcp
{
    struct ServiceBinding
    {
        NET_LUID InterfaceLuid{};
        std::string NetworkId;
        std::string InterfaceGuid;
        // Full canonical Settings JSON, not a lossy hash.
        std::string SettingsFingerprint;
        // Protected approval generation: configuration and ownership changes
        // require a new generation. Never accept this identity from a guest.
        std::string ApprovalRevision;
        Settings Configuration;
    };
    // Reread machine approval and verify the generation, interface identity and
    // settings. Lifecycle validates initial/revised machine journal records and
    // resolves native interface identities without launching host management.
    // Management validates the switch; transport checks gateway/LUID before sends.
    // Throw on withdrawal/change. Invoked before bind and before each send.
    using Reauthorize = std::function<void(ServiceBinding const&)>;
    struct ServiceScope { ServiceBinding Binding; std::filesystem::path Directory; };
    using ScopeProvider = std::function<std::vector<ServiceScope>()>;
    using ScopeReady = std::function<void(ServiceBinding const&)>;
    using ScopeStartup = std::function<void(ServiceBinding const&, LeaseEvidence::StartupSummary const&)>;
    using ScopeFault = std::function<void(ServiceBinding const&, std::string const&)>;
    // One persistent exclusive UDP/67 transport, refreshed between receives.
    void RunDhcpServices(ScopeProvider const& scopes, HANDLE stopping,
        Reauthorize const& authorize, ScopeReady const& ready = {}, ScopeFault const& fault = {},
        ScopeStartup const& startup = {});
    // Blocking service worker. Stopping is the RuntimeService Context::Stopping
    // event. On failure propagate to the service supervisor; never silently
    // advertise a functioning DHCP service. No DHCP Server role is required.
    void RunDhcpService(ServiceBinding const& binding,
        std::filesystem::path const& protectedDirectory, HANDLE stopping,
        Reauthorize const& authorize, std::function<void()> const& ready = {});
}
