// Portable fixture for the native checkpoint UI/worker request and catalog edit.
#include "NativeCheckpointRequest.h"
#include <iostream>
#include <utility>

using Json = nlohmann::json;

namespace
{
    char const FirstCheckpointId[] = "12abcdef-1234-4abc-8def-0123456789ab";
    char const SecondCheckpointId[] = "23abcdef-1234-4abc-8def-0123456789ab";
    char const MissingCheckpointId[] = "34abcdef-1234-4abc-8def-0123456789ab";
    unsigned checks = 0, failures = 0;
    void Check(bool pass, char const* message)
    {
        ++checks;
        if (!pass) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
    }
    bool Rejected(Json const& request)
    {
        try { (void)NanaBox::ParseNativeCheckpointRequest(request); }
        catch (std::exception const&) { return true; }
        return false;
    }
}

int main()
{
    Json request = {{"Version", 1}, {"Action", "Rename"}, {"ExpectedRevision", 9},
        {"Id", "{12ABCDEF-1234-4ABC-8DEF-0123456789AB}"}, {"Name", "启动前 · Before upgrade"}};
    auto typed = NanaBox::ParseNativeCheckpointRequest(request);
    Check(typed.Action == NanaBox::NativeCheckpointAction::Rename, "typed operation kind");
    Check(typed.Id == FirstCheckpointId && typed.ExpectedRevision == 9, "GUID canonicalization and exact revision");
    Check(typed.Name == request.at("Name").get<std::string>(), "Unicode label intact");
    auto copy = request;
    copy.erase("ExpectedRevision");
    Check(Rejected(copy), "missing revision");
    copy["ExpectedRevision"] = -1;
    Check(Rejected(copy), "negative revision");
    copy["ExpectedRevision"] = 9.0;
    Check(Rejected(copy), "noninteger revision");
    copy = request; copy.erase("Name");
    Check(Rejected(copy), "missing name");
    copy = request; copy["Name"] = 777;
    Check(Rejected(copy), "nonstring name");
    for (auto const& bad : {std::string(), std::string("   "), std::string("line\nfeed"),
            std::string("tab\tlabel"), std::string("x\0y", 3), std::string(4097,'z')})
    {
        copy = request; copy["Name"] = bad;
        Check(Rejected(copy), "reject blank, overlong and non-display name");
    }
    copy = request; copy["Id"] = "00000000-0000-0000-0000-000000000000";
    Check(Rejected(copy), "zero ID");
    copy = request; copy["Id"] = "old-name";
    Check(Rejected(copy), "names are not identity");
    copy = request; copy["Path"] = "C:\\unexpected.vhdx";
    Check(Rejected(copy), "no path/command parameters");
    copy = request; copy["Policy"] = Json::object();
    Check(Rejected(copy), "no create policy");
    copy = request; copy["IncludeDescendants"] = true;
    Check(Rejected(copy), "no descendant cascade");

    Json catalog = {{"Revision",9}, {"CurrentParentId", SecondCheckpointId},
        {"ActiveDisks", Json::array({"live.vhdx"})}, {"Checkpoints", Json::array({
        Json{{"Id","{12ABCDEF-1234-4ABC-8DEF-0123456789AB}"},{"ParentId",""},{"Name","first"},
            {"Mode","Production"},{"Disks",Json::array({"first.vhdx"})}},
        Json{{"Id",SecondCheckpointId},{"ParentId",FirstCheckpointId},{"Name","second"},{"Mode","Standard"},
            {"StateCapture",{{"Memory","second.vmrs"}}}}
        })}};
    auto unchanged = catalog;
    Check(NanaBox::RenameNativeCheckpointLabel(catalog, typed.Id, typed.Name), "selected record updated");
    Check(catalog.at("Checkpoints").at(0).at("Name") == typed.Name, "label readback");
    unchanged["Checkpoints"][0]["Name"] = typed.Name;
    Check(catalog == unchanged, "parent, branch, disk, memory, identity and revision unchanged in edit");
    Check(!NanaBox::RenameNativeCheckpointLabel(catalog, MissingCheckpointId, typed.Name) && catalog == unchanged,
        "absent checkpoint does not alter catalog");
    try
    {
        (void)NanaBox::RenameNativeCheckpointLabel(catalog, FirstCheckpointId, "");
        Check(false, "backend rejects blank name independently");
    }
    catch (std::invalid_argument const&) { Check(catalog == unchanged, "refused edit leaves catalog intact"); }

    std::cout << "Native checkpoint rename: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
