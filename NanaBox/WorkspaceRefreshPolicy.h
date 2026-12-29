// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <atomic>
#include <iterator>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace NanaBox::WorkspaceRefresh
{
    enum class VisibleAction { Idle, Submitting, AwaitingObservation };

    constexpr VisibleAction ActionStatus(bool receiptPresent, bool resultReady) noexcept
    {
        if (!receiptPresent) return VisibleAction::Idle;
        return resultReady ? VisibleAction::AwaitingObservation : VisibleAction::Submitting;
    }

    // A connection may be offered only for a valid observed running/paused
    // card when neither a local action nor the service's pending action is
    // outstanding. During that window the last observation may be stale.
    constexpr bool CanConnect(bool valid, bool actionPending, std::string_view state) noexcept
    {
        return valid && !actionPending && (state == "Running" || state == "Paused");
    }

    // The browse/open entry point must not turn a known transition or
    // unsupported runtime state into a fresh standalone launch.
    constexpr bool CanLaunchStandalone(std::string_view observedState) noexcept
    {
        return observedState.empty() || observedState == "Stopped";
    }

    // The path-based row representation cannot resolve two matching identities.
    template <typename Iterator, typename Predicate>
    Iterator FindUniqueMatch(Iterator first, Iterator last, Predicate predicate)
    {
        auto match = std::find_if(first, last, predicate);
        return match != last && std::none_of(std::next(match), last, predicate) ? match : last;
    }

    // A periodic refresh cannot silently retarget a selected action. Initial
    // population and explicit search can still select the first visible row.
    constexpr int RenderedSelection(std::size_t count, int matched, bool selectFirstWhenMissing) noexcept
    {
        if (matched >= 0 && static_cast<std::size_t>(matched) < count) return matched;
        return count && selectFirstWhenMissing ? 0 : -1;
    }

    // An ambiguous rendered row is visible but cannot be selected by a path-only UI.
    constexpr int RenderedSelectableSelection(std::size_t count, int matched,
        int firstSelectable, bool selectFirstWhenMissing) noexcept
    {
        auto const retained = RenderedSelection(count, matched, false);
        if (retained >= 0) return retained;
        return selectFirstWhenMissing ? RenderedSelection(count, firstSelectable, false) : -1;
    }

    // Exactly the dynamic fields consumed when building a QuickStart card.
    // Keep this a presentation projection, never an authorization or identity cache.
    struct WorkspaceCard
    {
        std::wstring Path, Title, Location, Icon, Description, AutomationId, AutomationName, Tooltip;
        bool Selectable = false;
        bool operator==(WorkspaceCard const&) const = default;
    };
    struct WorkspaceCardView
    {
        std::wstring Query, Scope;
        std::uint16_t Language = 0;
        std::vector<WorkspaceCard> Cards;
        bool operator==(WorkspaceCardView const&) const = default;
    };
    inline bool RequiresCardRebuild(std::optional<WorkspaceCardView> const& rendered,
        WorkspaceCardView const& current, std::size_t actualItems) noexcept
    {
        return !rendered || actualItems != current.Cards.size() || *rendered != current;
    }
    constexpr bool RequiresSelectionUpdate(int actual, int desired) noexcept { return actual != desired; }

    // A whole refresh failed: retain workspace/configuration identity, not any
    // previously observed power state or foreground runtime identity.
    template <typename Rows>
    bool InvalidateRuntimeObservations(Rows& rows)
    {
        bool changed = false;
        for (auto& row : rows)
        {
            changed = changed || row.RuntimeState != "Unknown";
            row.RuntimeState = "Unknown";
            row.ForegroundRuntimeId.clear();
            row.RuntimeDiagnostic.clear();
            row.RuntimeBuildDiagnostic.clear();
        }
        return changed;
    }

    // Keep the per-worker RPC within the shared discovery budget.
    constexpr std::uint32_t StatusBudget(std::uint64_t now, std::uint64_t deadline) noexcept
    {
        if (now >= deadline) return 0;
        auto left = deadline - now;
        return static_cast<std::uint32_t>(left < 200 ? left : 200);
    }

    // Discovery of foreground windows is independent of reading service catalogs.
    // Only an unavailable catalog (or failure of enumeration itself) needs a cache.
    struct ServiceFailures
    {
        std::map<std::wstring, std::uint32_t> ByService;
        std::optional<std::uint32_t> Enumeration;

        std::optional<std::uint32_t> CachedResult(std::wstring const& service) const
        {
            auto found = ByService.find(service);
            if (found != ByService.end()) return found->second;
            return Enumeration;
        }
    };

    // One worker publishes the result once; the page's UI thread claims it.
    // Publication and delivery are different: a refresh must not discard a
    // ready but unreported failure, including during a modal dialog's message loop.
    template <class Message>
    class ActionReceipt
    {
    public:
        struct Result
        {
            std::int32_t HResult = 0;
            Message Description;
        };

    private:
        Result Value{};
        std::atomic_bool Ready{false}, Delivered{false};
        bool Claimed = false; // UI thread only

    public:
        void Publish(Result result) noexcept
        {
            static_assert(std::is_nothrow_move_assignable_v<Result>);
            Value = std::move(result);
            Ready.store(true, std::memory_order_release);
        }

        bool ResultReady() const noexcept { return Ready.load(std::memory_order_acquire); }

        Result const* TryTakeResult() noexcept
        {
            if (Claimed || !ResultReady()) return nullptr;
            Claimed = true;
            return &Value;
        }

        void MarkDelivered() noexcept
        {
            if (Claimed) Delivered.store(true);
        }

        static std::shared_ptr<std::atomic_bool> CompletionSignal(std::shared_ptr<ActionReceipt> const& receipt) noexcept
        {
            if (!receipt) return {};
            return {receipt, &receipt->Delivered};
        }
    };

    // Snapshot the delivered request *before* discovery. An in-flight refresh
    // cannot consume a later completion, even if both occurred in one clock tick.
    class Observation
    {
        using Receipt = std::shared_ptr<std::atomic_bool>;
        Receipt Completed;

    public:
        explicit Observation(Receipt const& current) noexcept :
            Completed(current && current->load() ? current : nullptr) {}

        bool PresenceDiscovered = false;
        bool ServiceInventoryComplete = false;
        bool ManagedTargetKnown = false;

        // Call only after publishing this refresh. A complete catalog fences
        // both aliases even if its worker is unavailable: the Unknown row
        // remains disabled, but unrelated VMs need not stay locked.
        bool MayRetire(Receipt const& current, bool managed) const noexcept
        {
            if (!Completed || Completed != current) return false;
            return managed ? (ServiceInventoryComplete || ManagedTargetKnown) : PresenceDiscovered;
        }
    };
}
