// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// MSVC /Zs only: no main, no service initialization, no live calls.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../GuestTool/WindowsGuestToolNativeSocket.h"
#include "../GuestTool/WindowsGuestToolNativeRendezvous.h"
#include "../GuestTool/WindowsGuestToolNativeOfferTransport.h"
#include "../GuestTool/WindowsGuestToolNativeLedgerWindows.h"
#include "../GuestTool/WindowsGuestToolNativePublisherTrustWindows.h"
#include <type_traits>

namespace Native=NanaBox::GuestToolOwnedUpdate;
namespace Detached=Native::Detached;
namespace Lifecycle=Native::Lifecycle;
namespace Transport=Native::Transport;
namespace Ledger=Native::Ledger;

struct ScheduleExit { bool operator()()const; };
struct ExitedWorker { Ledger::Process operator()(Ledger::Process)const; };
struct UncalledStream
{
    bool Write(unsigned char const*,std::size_t,Transport::Clock::time_point);
    bool Read(unsigned char*,std::size_t,Transport::Clock::time_point);
    bool ShutdownSend();
    bool ExpectEof(Transport::Clock::time_point);
    void Close()noexcept;
};
static_assert(std::is_same_v<decltype(Detached::Launch(std::declval<Native::StageOperation const&>(),
    std::declval<std::vector<unsigned char> const&>())),Detached::Offer>);
static_assert(std::is_same_v<decltype(Detached::Run(nullptr,nullptr,nullptr,nullptr,
    std::declval<Native::NativePublisherPin const&>())),Lifecycle::State>);

// Instantiate the template bodies; no code in this TU is resolved or run.
Transport::Result CheckSameSocketOwnerAdapter(Detached::Offer& offer,Transport::Binding const& binding,
    Transport::Frame const& frame)
{
    Transport::OneStreamOffer stream{UncalledStream{}};
    return stream.AcceptOnParent(binding,frame,[&]{return offer.ReadyForAcceptance();},
        [&](auto& gate,auto const& receipt,auto origin)
        {
            return offer.ExitAfterAccepted(gate,&receipt,origin,ScheduleExit{});
        });
}
Transport::Result CheckSameSocketHostAdapter(Transport::RuntimeIdentity const& runtime,
    Native::StageOperation const& operation)
{
    Transport::OneStreamOffer stream{UncalledStream{}};
    return stream.AcknowledgeOnRuntime(runtime,operation);
}
bool CheckDurableAdapter(Ledger::WindowsStore& store,Ledger::Record const& expected,
    Ledger::Record const& requested)
{
    Ledger::SaveThen(store,expected,requested,[]{});
    const auto observed=store.Snapshot();
    return store.DeleteCompletedWorkerCopy(observed,ExitedWorker{});
}

#if defined(_M_X64) || defined(__x86_64__)
static_assert(std::is_same_v<decltype(Native::PublisherTrust::LoadConfiguredPublisher()),
    Native::PublisherTrust::Config>);
#endif

Native::Transport::Result CheckActualWinsockAdapter(SOCKET value,std::atomic<bool> const& stop,
    Native::Transport::RuntimeIdentity const& expected,Native::StageOperation const& operation)
{
    // Syntax-only: adopts the socket rather than reconnecting for ACCEPT.
    Native::Transport::OneStreamOffer stream{Native::Routing::AdoptedSocket{value,stop}};
    return stream.AcknowledgeOnRuntime(expected,operation);
}
