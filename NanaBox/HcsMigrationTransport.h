// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
// Winsock must precede Windows headers (also when consuming this header without PCH).
#include <winsock2.h>
#include "HcsMigrationPeerEnrollment.h"
#include <memory>

namespace NanaBox::HcsMigration
{
enum class ChannelPurpose { Control, Memory };
struct LocalHcsSocket
{
    HANDLE Socket=nullptr;
    // Keep this alive until HCS has completed and released the socket resource.
    std::shared_ptr<void> Lifetime;
};
// There is deliberately no public constructor, authentication flag setter,
// credential callback, guest ticket, or raw remote-socket accessor.
class AuthenticatedPeerChannel final : public std::enable_shared_from_this<AuthenticatedPeerChannel>
{
    struct Impl;
    std::unique_ptr<Impl> State;
    explicit AuthenticatedPeerChannel(std::unique_ptr<Impl>);
public:
    // Transfer ownership of an already-connected TCP socket, including on failure.
    // Caller owns WSAStartup/WSACleanup and endpoint selection from host configuration.
    static std::shared_ptr<AuthenticatedPeerChannel> Connect(SOCKET,PeerEnrollment const&,ChannelPurpose=ChannelPurpose::Control);
    static std::shared_ptr<AuthenticatedPeerChannel> Accept(SOCKET,PeerEnrollment const&,ChannelPurpose=ChannelPurpose::Control);
    ~AuthenticatedPeerChannel();
    AuthenticatedPeerChannel(AuthenticatedPeerChannel const&)=delete;
    AuthenticatedPeerChannel& operator=(AuthenticatedPeerChannel const&)=delete;
    PeerBinding const& Binding()const noexcept;
    void SendControl(Json const&);
    Json ReceiveControl();
    Json RoundTrip(Json const&);
    // A dedicated Memory channel is consumed once. Both peers call this after
    // Connect/Accept returns. HCS gets only the local plaintext TCP endpoint.
    LocalHcsSocket OpenHcsDataBridge();
    void Cancel()noexcept;
};
}
