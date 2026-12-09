// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestCacheReclaimClient.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace NanaBox
{
    // One instance belongs to one retained VM epoch. The guest starts disabled;
    // only this owner renews its short authorization over the parent socket.
    class GuestCacheReclaimController
    {
        winrt::guid const RuntimeId;
        mutable std::mutex Gate;
        std::condition_variable Wake;
        bool Enabled = true;
        bool Suspended = true;
        bool ResetNeeded = true;
        bool DisabledConfirmed = false;
        bool MayHaveLease = false;
        std::uint64_t Revision = 0;
        std::atomic<bool> Stopping{false};
        nlohmann::json State = {{"Enabled", true}, {"Mode", "DropCache"}, {"State", "Suspended"},
            {"GuestDisabledConfirmed", false}};
        std::thread Worker;

        void Run() noexcept
        {
            try
            {
                std::unique_lock lock(Gate);
                while (!Stopping)
                {
                    auto revision = Revision;
                    auto active = Enabled && !Suspended;
                    if (!active && DisabledConfirmed)
                    {
                        Wake.wait(lock, [&] { return Stopping || Revision != revision; });
                        continue;
                    }
                    auto reset = active && ResetNeeded;
                    lock.unlock();
                    std::optional<GuestCacheReclaimSnapshot> reply;
                    bool resetConfirmed = !reset;
                    if (reset)
                    {
                        auto disabled = RenewGuestCacheReclaim(RuntimeId, false, Stopping);
                        resetConfirmed = disabled && disabled->Mode == "Disabled" && disabled->State == "Disabled";
                    }
                    if (resetConfirmed && !Stopping)
                    {
                        // An enable can reach the guest even if its reply is
                        // lost or invalidated by a concurrent policy change.
                        MayHaveLease = MayHaveLease || active;
                        reply = RenewGuestCacheReclaim(RuntimeId, active, Stopping);
                    }
                    lock.lock();
                    if (Stopping) break;
                    if (revision != Revision) continue;
                    State["Enabled"] = Enabled;
                    State["Mode"] = Enabled ? "DropCache" : "Disabled";
                    DisabledConfirmed = !active && reply && reply->Mode == "Disabled" && reply->State == "Disabled";
                    State["GuestDisabledConfirmed"] = DisabledConfirmed;
                    if (active && resetConfirmed) ResetNeeded = false;
                    if (reply)
                    {
                        State["GuestMode"] = reply->Mode;
                        State["IdleSeconds"] = reply->IdleSeconds;
                        State["ReclaimCount"] = reply->ReclaimCount;
                        State["LastErrorCode"] = reply->LastErrorCode;
                    }
                    if (!active) State["State"] = Enabled ? "Suspended" : "Disabled";
                    else State["State"] = reply ? reply->State : "WaitingForGuest";
                    Wake.wait_for(lock, std::chrono::seconds(10), [&] { return Stopping || Revision != revision; });
                }
            }
            catch (...)
            {
                try { std::lock_guard lock(Gate); State["State"] = "Error"; }
                catch (...) {}
            }
        }

    public:
        explicit GuestCacheReclaimController(winrt::guid const& runtimeId)
            : RuntimeId(runtimeId), Worker([this] { Run(); }) {}

        ~GuestCacheReclaimController()
        {
            Stopping = true;
            Wake.notify_all();
            Worker.join();
            if (MayHaveLease)
            {
                std::atomic<bool> stop{false};
                (void)RenewGuestCacheReclaim(RuntimeId, false, stop);
            }
        }

        void SetEnabled(bool enabled)
        {
            std::lock_guard lock(Gate);
            if (Enabled == enabled) return;
            Enabled = enabled;
            ResetNeeded = true;
            DisabledConfirmed = false;
            ++Revision;
            State["Enabled"] = enabled;
            State["Mode"] = enabled ? "DropCache" : "Disabled";
            State["State"] = enabled ? (Suspended ? "Suspended" : "WaitingForGuest") : "Disabled";
            State["GuestDisabledConfirmed"] = false;
            Wake.notify_all();
        }

        void SetSuspended(bool suspended)
        {
            std::lock_guard lock(Gate);
            if (Suspended == suspended) return;
            Suspended = suspended;
            ResetNeeded = true;
            DisabledConfirmed = false;
            ++Revision;
            State["State"] = !Enabled ? "Disabled" : (suspended ? "Suspended" : "WaitingForGuest");
            State["GuestDisabledConfirmed"] = false;
            Wake.notify_all();
        }

        nlohmann::json Status() const
        {
            std::lock_guard lock(Gate);
            return State;
        }
    };
}
