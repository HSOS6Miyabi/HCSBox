#pragma once

#include "NetworkPortSettings.h"

#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include <type_traits>
#include <cstddef>

namespace NanaBox
{
    template<typename Adapter>
    bool SameNetworkAdapter(Adapter const& A, Adapter const& B)
    {
        return SameNetworkPortSettings(A.PortSettings, B.PortSettings) && A.Connected == B.Connected &&
            ((A.Connected && B.Connected) || A.RetainDisconnectedDevice == B.RetainDisconnectedDevice) &&
            UsesDynamicMacAddress(A) == UsesDynamicMacAddress(B) &&
            (UsesDynamicMacAddress(A) || A.MacAddress == B.MacAddress) && A.NetworkId == B.NetworkId &&
            A.FirewallCreatorId == B.FirewallCreatorId &&
            A.SuggestedSwitchId == B.SuggestedSwitchId &&
            A.SuggestedSwitchName == B.SuggestedSwitchName &&
            A.SuggestedSwitchSubnet == B.SuggestedSwitchSubnet;
    }

    // Remove must set Connected=false only after HCS has detached the device.
    // A two-argument Add receives the intended logical connection state; a
    // retained private device remains Connected=false after attachment.
    // CanReuse additionally verifies physical presence and policy state.
    // Callbacks preserve the actual state when an operation fails.
    template<typename Adapter, typename Remove, typename Add, typename OnError, typename CanReuse = std::nullptr_t>
    std::vector<Adapter> ReconcileNetworkAdapters(
        std::vector<Adapter> const& Previous, std::vector<Adapter> const& Desired,
        Remove remove, Add add, OnError error, CanReuse canReuse = nullptr)
    {
        std::map<std::string, Adapter> Old, New;
        for (auto const& Item : Previous)
            if (Item.EndpointId.empty() || !Old.emplace(Item.EndpointId, Item).second)
                throw std::invalid_argument("Invalid previous endpoint ID");
        for (auto const& Item : Desired)
            if (Item.EndpointId.empty() || !New.emplace(Item.EndpointId, Item).second)
                throw std::invalid_argument("Invalid desired endpoint ID");

        std::set<std::string> Failed, Unchanged;
        for (auto& Entry : Old)
        {
            auto It = New.find(Entry.first);
            bool Reusable = true;
            if constexpr (std::is_invocable_r_v<bool, CanReuse, Adapter const&, Adapter const&>)
                if (It != New.end()) Reusable = canReuse(Entry.second, It->second);
            if (It != New.end() && Reusable && SameNetworkAdapter(Entry.second, It->second))
            {
                Unchanged.insert(Entry.first);
                continue;
            }
            try { remove(Entry.second); }
            catch (...)
            {
                Failed.insert(Entry.first);
                error(Entry.second, "Remove");
            }
        }

        std::vector<Adapter> Result;
        for (auto Item : Desired)
        {
            auto It = Old.find(Item.EndpointId);
            if (Failed.count(Item.EndpointId))
            {
                Result.push_back(It->second);
                continue;
            }
            // A successful removal changes Old's logical state. That does not
            // make the detached device eligible for reuse (notably when a
            // connected retained NIC moves to its private network).
            if (It != Old.end() && Unchanged.count(Item.EndpointId))
            {
                // Display metadata can change without detaching the NIC or
                // replacing its endpoint, MAC address or connection state.
                // A dynamic address is observed runtime state, not an editable request.
                if (UsesDynamicMacAddress(Item)) Item.MacAddress = It->second.MacAddress;
                Result.push_back(Item);
                continue;
            }
            bool Attach = Item.Connected || Item.RetainDisconnectedDevice;
            bool LogicalConnection = Item.Connected;
            Item.Connected = false;
            if (Attach)
            {
                try
                {
                    if constexpr (std::is_invocable_v<Add, Adapter&, bool>) add(Item, LogicalConnection);
                    else add(Item);
                }
                catch (...) { error(Item, "Add"); }
            }
            Result.push_back(Item);
        }
        for (auto const& Entry : Old)
            if (!New.count(Entry.first) && Failed.count(Entry.first))
                Result.push_back(Entry.second);
        return Result;
    }
}
