#include "../NanaBox/ManagedPowerDelegation.h"
#include <Mile.Json.h>
#include <cassert>
#include <iostream>
using J = nlohmann::json;
using namespace NanaBox::ManagedPowerDelegation;

int main()
{
    std::string const sid = "S-1-5-21-1-2-3-1001";
    std::string const other = "S-1-5-21-1-2-3-1002";
    J profile{{"Id", "vm-a"}, {"RequestSequence", 42}, {"PendingAction", ""}};
    J request{{"Version", 1}, {"VmId", "vm-a"}, {"Verb", "Start"}, {"GrantRevision", 1},
        {"ExpectedSequence", 42}, {"RuntimeId", ""}, {"Generation", 0}};
    J observed{{"VmId", "vm-a"}, {"State", "Stopped"}, {"Verified", true}, {"Sequence", 42},
        {"RuntimeId", ""}, {"Generation", 0}};
    auto check = [&](std::string const& caller = "S-1-5-21-1-2-3-1001", std::uint64_t now = 25)
    { return Permits(request, profile, observed, caller, now); };
    auto rejects = [](auto test)
    {
        try { test(); } catch (std::invalid_argument const&) { return true; }
        return false;
    };
    assert(!check());
    assert(rejects([&]{ Change(profile, sid, 0, 20, 19, true, false); }));
    assert(rejects([&]{ Change(profile, sid, 0, 20, 21 + MaxLifetime, true, false); }));
    profile["ManagedPowerDelegation"] = Change(profile, sid, 0, 20, 100, true, false);
    assert(check());
    assert(!check(other));
    assert(!check(sid, 100));
    assert(!check(sid, 19));
    profile["RuntimeRole"] = "Utility";
    assert(!check());
    profile.erase("RuntimeRole");
    profile["ForcedStopTarget"] = J::object();
    assert(!check());
    profile.erase("ForcedStopTarget");
    assert(rejects([&]{ Change(profile, sid, 0, 20, 0, false, false); }));
    request["Path"] = "never accepted";
    assert(rejects([&]{ (void)check(); }));
    request.erase("Path");
    observed["Verified"] = false;
    assert(!check());
    observed["Verified"] = true;
    profile["PendingAction"] = "Start";
    assert(!check());
    profile["PendingAction"] = "";
    observed["Sequence"] = 41;
    assert(!check());
    observed["Sequence"] = 42;
    request["VmId"] = "other-vm";
    assert(!check());
    request["VmId"] = "vm-a";
    request["Verb"] = "ForceStop";
    assert(!check());
    request["Verb"] = "Stop";
    request["RuntimeId"] = observed["RuntimeId"] = "runtime-a";
    request["Generation"] = observed["Generation"] = 7;
    observed["State"] = "Running";
    assert(!check());
    profile["ManagedPowerDelegation"] = Change(profile, sid, 1, 21, 100, false, true);
    assert(!check());
    request["GrantRevision"] = 2;
    assert(check());
    observed["Generation"] = 8;
    assert(!check());
    observed["Generation"] = 7;
    observed["RuntimeId"] = "runtime-b";
    assert(!check());
    observed["RuntimeId"] = "runtime-a";
    profile["ManagedPowerDelegation"] = Change(profile, sid, 2, 25, 0, false, false);
    request["GrantRevision"] = 3;
    assert(!check());
    assert(Policy(profile).at("Grants").empty());
    std::cout << "23 managed power grant and admission tests passed\n";
}
