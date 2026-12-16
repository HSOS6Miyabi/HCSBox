// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/NativeCheckpointRecoveryPolicy.h"
#include <cassert>

int main()
{
    using NanaBox::PendingCheckpointJournalRetainsRuntimeReferences;
    using J=nlohmann::json;
    auto op=J{{"Kind","Create"},{"Phase","Prepared"},{"Payload",J::object()}};
    assert(!PendingCheckpointJournalRetainsRuntimeReferences(nullptr));
    for(auto kind : {"Create","Restore","Consolidate","RemoveGraph"})
    {
        op["Kind"]=kind;
        assert(!PendingCheckpointJournalRetainsRuntimeReferences(&op));
    }
    for(auto phase : {""," \t\n","OnlineAwaitingGuestThaw","SavingContinuation"})
    {
        op["Phase"]=phase;
        assert(PendingCheckpointJournalRetainsRuntimeReferences(&op));
    }
    op["Phase"]="Prepared";
    for(J kind : {J("Unknown"),J(""),J(false),J(nullptr)})
    {
        op["Kind"]=kind;
        assert(PendingCheckpointJournalRetainsRuntimeReferences(&op));
    }
    op.erase("Kind");
    assert(PendingCheckpointJournalRetainsRuntimeReferences(&op));
}
