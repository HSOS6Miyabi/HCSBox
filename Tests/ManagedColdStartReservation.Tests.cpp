#include "../NanaBox/ManagedColdStartReservation.h"
#include <nlohmann/json.hpp>
#include <cassert>
#include <stdexcept>

using J = nlohmann::json;
using NanaBox::ManagedColdStartReservation::Consume;
using NanaBox::ManagedPowerDelegation::Change;

int main()
{
    std::string sid = "S-1-5-21-1-2-3-1001", ticket = "ticket", digest(64, 'a');
    J row{{"Id", "vm"}, {"Phase", "Starting"}, {"PendingAction", "DelegatedStart"},
        {"RequestSequence", 9}, {"ProcessId", 10}, {"CreationTime", 11}};
    row["ManagedPowerDelegation"] = Change(row, sid, 0, 1, 100, true, false);
    row["DelegatedStart"] = {{"Id", ticket}, {"Sid", sid}, {"GrantRevision", 1}, {"Sequence", 9},
        {"SnapshotDigest", digest}, {"ExpiresUnix", 100}, {"SubmitBeforeTick", 500}, {"ServicePid", 8},
        {"ServiceCreation", 9}, {"Dispatched", true}};
    auto consume = [&]() { return Consume(row, row.at("DelegatedStart"), ticket, digest, 30, 100, 8, 9, 10, 11); };
    auto refusal = [&]()
    {
        try { (void)consume(); } catch (std::exception const&) { return true; }
        return false;
    };
    auto baseline = row;
    auto done = consume();
    assert(done.at("PendingAction") == "" && !done.contains("DelegatedStart"));
    assert(done.at("RequestSequence") == 9 && row == baseline);
    row = done; assert(refusal()); row = baseline;
    for (auto field : {"Id", "Sid", "SnapshotDigest"}) { row["DelegatedStart"][field] = "unbound"; assert(refusal()); row = baseline; }
    for (auto field : {"GrantRevision", "Sequence", "ServicePid", "ServiceCreation"})
    { row["DelegatedStart"][field] = 0; assert(refusal()); row = baseline; }
    row["DelegatedStart"]["ExpiresUnix"] = 30; assert(refusal()); row = baseline;
    row["DelegatedStart"]["SubmitBeforeTick"] = 100; assert(refusal()); row = baseline;
    row["DelegatedStart"]["Dispatched"] = false; assert(refusal()); row = baseline;
    row["RuntimeRole"] = "utility"; assert(refusal()); row = baseline;
    row["Phase"] = "Running"; assert(refusal()); row = baseline;
    row["PendingAction"] = "Start"; assert(refusal()); row = baseline;
    row["CreationTime"] = 12; assert(refusal()); row = baseline;
    row["ProcessId"] = 11; assert(refusal()); row = baseline;
    row["ManagedPowerDelegation"] = Change(row, sid, 1, 40, 0, false, false); assert(refusal()); row = baseline;
    row["DelegatedStart"]["Command"] = "extra"; assert(refusal());
}
