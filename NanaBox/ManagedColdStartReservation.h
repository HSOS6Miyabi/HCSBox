#pragma once
#include "ManagedPowerDelegation.h"

namespace NanaBox::ManagedColdStartReservation
{
    // Resolve from the protected registration, never the request.
    template<class J>
    J Snapshot(J const& profile, std::string const& digest, std::uint64_t sequence)
    {
        return {{"VmId", profile.at("Id")}, {"Sequence", sequence}, {"Verified", true},
            {"State", "Stopped"}, {"RuntimeId", ""}, {"Generation", 0}, {"SnapshotDigest", digest}};
    }

    template<class J>
    void Validate(J const& reservation)
    {
        ManagedPowerDelegation::Fields(reservation, {"Id", "Sid", "GrantRevision", "Sequence",
            "SnapshotDigest", "ExpiresUnix", "SubmitBeforeTick", "ServicePid", "ServiceCreation", "Dispatched"});
    }

    // The caller holds the protected catalog lock. New state is returned
    // without mutating the input; the eventual caller must publish once.
    template<class J>
    J Consume(J const& row, J const& reservation, std::string const& ticket,
        std::string const& digest, std::uint64_t now, std::uint64_t tick,
        std::uint64_t servicePid, std::uint64_t serviceCreation,
        std::uint64_t workerPid, std::uint64_t workerCreation)
    {
        using namespace ManagedPowerDelegation;
        Validate(reservation);
        auto sequence = Number(reservation.at("Sequence"));
        if (!sequence || !reservation.at("Dispatched").template get<bool>() || reservation.at("Id") != ticket || reservation.at("SnapshotDigest") != digest ||
            row.at("RequestSequence") != sequence || row.at("PendingAction") != "DelegatedStart" ||
            row.at("Phase") != "Starting" || row.at("ProcessId") != workerPid || !workerPid ||
            row.at("CreationTime") != workerCreation || !workerCreation || !servicePid || !serviceCreation ||
            reservation.at("ServicePid") != servicePid || reservation.at("ServiceCreation") != serviceCreation ||
            !now || now >= Number(reservation.at("ExpiresUnix")) || tick >= Number(reservation.at("SubmitBeforeTick")))
            throw std::invalid_argument("Cold start reservation is absent, stale or consumed.");
        auto admitted = row;
        admitted["PendingAction"] = "";
        admitted.erase("DelegatedStart");
        auto observed = Snapshot(row, digest, sequence);
        J request{{"Version", 1}, {"VmId", row.at("Id")}, {"Verb", "Start"},
            {"GrantRevision", reservation.at("GrantRevision")}, {"ExpectedSequence", sequence},
            {"RuntimeId", ""}, {"Generation", 0}};
        if (!Permits(request, admitted, observed, reservation.at("Sid").template get<std::string>(), now))
            throw std::invalid_argument("Delegated Start grant is no longer valid.");
        return admitted;
    }
}
