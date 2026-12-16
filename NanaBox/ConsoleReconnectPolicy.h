#pragma once
#include <memory>
#include <thread>
#include <utility>

namespace NanaBox
{
    // The hosted ActiveX control and its window are owned by one UI thread.
    // Keep the callback's guard independent of the raw window pointer.
    class ConsoleControlCallbackGate
    {
        struct Lease
        {
            std::thread::id Owner = std::this_thread::get_id();
            bool Active = true;
        };
        std::shared_ptr<Lease> m_Lease;

    public:
        using WeakLease = std::weak_ptr<Lease>;

        ~ConsoleControlCallbackGate() { Revoke(); }
        ConsoleControlCallbackGate() = default;
        ConsoleControlCallbackGate(ConsoleControlCallbackGate const&) = delete;
        ConsoleControlCallbackGate& operator=(ConsoleControlCallbackGate const&) = delete;

        void Revoke() noexcept
        {
            // Only the UI owner thread creates or revokes a control lease.
            if (m_Lease) m_Lease->Active = false;
            m_Lease.reset();
        }

        WeakLease Replace()
        {
            Revoke();
            m_Lease = std::make_shared<Lease>();
            return m_Lease;
        }

        template<class Callback>
        static bool Dispatch(WeakLease const& weak, Callback&& callback)
        {
            auto lease = weak.lock();
            if (!lease || lease->Owner != std::this_thread::get_id() || !lease->Active)
                return false;
            std::forward<Callback>(callback)();
            return true;
        }
    };

    // Values follow Microsoft's IMsTscAxEvents::OnDisconnected and
    // ExtendedDisconnectReasonCode documentation. Kept independent of COM
    // headers so the retry policy can be checked without an ActiveX control.
    constexpr bool ShouldRetryConsoleDisconnect(long reason, long extendedReason,
        bool running, bool powerTransitionPending, bool explicitModeChange) noexcept
    {
        constexpr long ReplacedByOtherConnection = 5;
        constexpr long NoExtendedInfo = 0;
        constexpr long LocalDisconnect = 1;
        constexpr long RemoteDisconnectByUser = 2;
        constexpr long RemoteDisconnectByServer = 3;

        if (!running || powerTransitionPending ||
            extendedReason == ReplacedByOtherConnection)
            return false;
        if (explicitModeChange) return true;
        if (reason == LocalDisconnect || reason == RemoteDisconnectByUser ||
            reason == RemoteDisconnectByServer) return false;
        // Extended 1/2/11/12: explicit admin/user action; 3/4: server
        // session-limit policy (not a network timeout); 7-10: denied/security;
        // 25/26: shutdown/reboot; 256-267: licensing; 768: credentials;
        // protocol-range values: protocol failures, not network disconnects.
        // Extended 6 is server memory exhaustion and may recover on a poll.
        constexpr long ServerOutOfMemory = 6;
        if (extendedReason != NoExtendedInfo &&
            extendedReason != ServerOutOfMemory) return false;
        switch (reason)
        {
        case 0:    // NoInfo: endpoint/transport vanished without detail.
        case 4:    // Existing startup-failure convention in MainWindow.
        case 7:    // OnConnectorError's existing synthetic disconnect reason.
        case 264:  // disconnectReasonConnectionTimedOut
        case 516:  // disconnectReasonSocketConnectFailed
        case 1028: // disconnectReasonSocketRecvFailed
        case 1796: // disconnectReasonTimeoutOccurred
        case 2308: // disconnectReasonAtClientWinsockFDCLOSE
            return true;
        default:
            return extendedReason == ServerOutOfMemory;
        }
    }
}
