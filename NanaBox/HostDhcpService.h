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
    // Must reread protected machine approval and verify the live HCN network is
    // NanaBox-owned, Internal, and still owns this interface LUID and settings.
    // Throw on withdrawal/change. Invoked before bind and before each send.
    using Reauthorize = std::function<void(ServiceBinding const&)>;
    // Blocking service worker. Stopping is the RuntimeService Context::Stopping
    // event. On failure propagate to the service supervisor; never silently
    // advertise a functioning DHCP service. No DHCP Server role is required.
    void RunDhcpService(ServiceBinding const& binding,
        std::filesystem::path const& protectedDirectory, HANDLE stopping,
        Reauthorize const& authorize, std::function<void()> const& ready = {});
}
