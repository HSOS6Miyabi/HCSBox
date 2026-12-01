#include "HcsVmGroupFileAccessRequest.h"
#include <iostream>
#include <stdexcept>
#include <string>

using NanaBox::HcsVmGroupFiles::Json;
using NanaBox::HcsVmGroupFiles::Request;

namespace
{
    constexpr char Owner[] = "S-1-5-32-544";
    constexpr char Id[] = "11111111-1111-4111-8111-111111111111";
    constexpr char RequestId[] = "22222222-2222-4222-8222-222222222222";
    constexpr char FileIdentity[] = "123:0123456789abcdef0123456789abcdef";

    int Checks = 0;
    int Failures = 0;

    void Check(bool condition, char const* label)
    {
        ++Checks;
        if (!condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }

    template<class Fn> void Reject(char const* label, Fn&& operation)
    {
        bool rejected = false;
        try { operation(); }
        catch (std::exception const&) { rejected = true; }
        Check(rejected, label);
    }

    Json Acl()
    {
        return {{"Owner", Owner}, {"Group", Owner}, {"Control", 36868}, {"AclRevision", 2}, {"Aces", Json::array()}};
    }

    Json RequestBase(char const* action)
    {
        return {{"Version", 1}, {"Action", action}, {"OwnerSid", Owner},
            {"Scope", "HostVirtualMachineGroup"}};
    }

    Json CreateRequest()
    {
        auto value = RequestBase("HcsVmGroupFileAccessCreateFile");
        value["RequestId"] = RequestId; value["ExpectedRevision"] = 0; value["Confirmed"] = true;
        value["SourceFilePath"] = "C:\\Data\\disk.vhdx";
        return value;
    }

    Json GrantRequest()
    {
        auto value = RequestBase("HcsGrantVmGroupAccess");
        value["Id"] = Id; value["RequestId"] = RequestId; value["ExpectedRevision"] = 9;
        value["Confirmed"] = true; value["ExpectedFileIdentity"] = FileIdentity;
        value["ExpectedAclFingerprint"] = Acl();
        return value;
    }

    void AllActionsHavePurePositiveFixtures()
    {
        auto capabilities = NanaBox::HcsVmGroupFiles::Parse({{"Version", 1}, {"Action", "HcsVmGroupFileAccessCapabilities"}});
        Check(capabilities.Operation == NanaBox::HcsVmGroupFiles::Action::Capabilities, "Capabilities action parsed");

        auto journalJson = RequestBase("HcsVmGroupFileAccessJournal");
        Check(NanaBox::HcsVmGroupFiles::Parse(journalJson).Operation == NanaBox::HcsVmGroupFiles::Action::Journal,
            "Journal action parsed");

        auto create = NanaBox::HcsVmGroupFiles::Parse(CreateRequest());
        Check(create.Operation == NanaBox::HcsVmGroupFiles::Action::CreateFile &&
            create.SourceFilePath == "C:\\Data\\disk.vhdx" && create.Confirmed,
            "CreateFile action parsed without filesystem access");

        auto inspectJson = RequestBase("HcsVmGroupFileAccessInspect"); inspectJson["Id"] = Id;
        Check(NanaBox::HcsVmGroupFiles::Parse(inspectJson).Operation == NanaBox::HcsVmGroupFiles::Action::Inspect,
            "Inspect action parsed with a scoped file ID");

        auto grant = NanaBox::HcsVmGroupFiles::Parse(GrantRequest());
        Check(grant.Operation == NanaBox::HcsVmGroupFiles::Action::Grant && grant.Id == Id &&
            grant.RequestId == RequestId && grant.ExpectedRevision == 9 && grant.Confirmed,
            "Grant action parsed with identity/revision/confirmation/ACL fingerprint");

        auto revokeJson = GrantRequest(); revokeJson["Action"] = "HcsRevokeVmGroupAccess";
        Check(NanaBox::HcsVmGroupFiles::Parse(revokeJson).Operation == NanaBox::HcsVmGroupFiles::Action::Revoke,
            "Revoke action parsed");
    }

    void ActionsRejectUnknownFieldsAndInvalidScope()
    {
        auto value = GrantRequest(); value["SelectedGroupId"] = Id;
        Reject("caller-selected SelectedGroupId is rejected as unknown", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = GrantRequest(); value["Extra"] = nullptr;
        Reject("unknown null-valued field is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = RequestBase("HcsVmGroupFileAccessJournal"); value.erase("OwnerSid");
        Reject("Journal requires an explicit owner SID", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = RequestBase("HcsVmGroupFileAccessJournal"); value.erase("Scope");
        Reject("Journal requires explicit scope", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = RequestBase("HcsVmGroupFileAccessJournal"); value["Scope"] = "SelectedGroup";
        Reject("a synthetic selected-group scope is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = RequestBase("NotARequestAction");
        Reject("unknown action is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = RequestBase("HcsVmGroupFileAccessCapabilities"); value["OwnerSid"] = Owner;
        Reject("Capabilities rejects owner/scope fields outside its shape", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
    }

    void SidAndGuidSyntaxIsChecked()
    {
        for (auto sid : {"S-1-5-32-05", "S-1-5--544", "S-1-5-4294967296", "S-2-5-32-544", "S-1-5-32-544-1-2-3-4-5-6-7-8-9-10-11-12-13-14-15"})
        {
            auto value = RequestBase("HcsVmGroupFileAccessJournal"); value["OwnerSid"] = sid;
            Reject("malformed/noncanonical owner SID is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
        for (auto sid : {Json(nullptr), Json(true), Json(7)})
        {
            auto value = RequestBase("HcsVmGroupFileAccessJournal"); value["OwnerSid"] = sid;
            Reject("null/Boolean/numeric owner SID is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
        auto value = GrantRequest(); value["RequestId"] = nullptr;
        Reject("null RequestId is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = GrantRequest(); value["RequestId"] = "00000000-0000-0000-0000-000000000000";
        Reject("zero RequestId is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = GrantRequest(); value["Id"] = "not-a-uuid";
        Reject("invalid target Id is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = GrantRequest(); value["Id"] = "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA";
        Check(NanaBox::HcsVmGroupFiles::Parse(value).Id == "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
            "uppercase UUID normalizes canonically");
        value["RequestId"] = "BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB";
        Check(NanaBox::HcsVmGroupFiles::Parse(value).RequestId == "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
            "uppercase request UUID normalizes canonically");
    }

    void ConfirmationAndRevisionBoundariesAreChecked()
    {
        for (auto version : {Json(nullptr), Json(true), Json("1"), Json(1.5), Json::parse("18446744073709551616")})
        {
            auto value = GrantRequest(); value["Version"] = version;
            Reject("null/Boolean/string/fractional/overflow request version is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
        for (auto confirmed : {Json(false), Json(nullptr), Json(1), Json("true")})
        {
            auto value = GrantRequest(); value["Confirmed"] = confirmed;
            Reject("non-true Boolean or non-Boolean confirmation is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
        for (auto revision : {Json(nullptr), Json(true), Json(-1), Json(0.5), Json::parse("18446744073709551616")})
        {
            auto value = GrantRequest(); value["ExpectedRevision"] = revision;
            Reject("null/Boolean/negative/fractional/overflow revision is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
        auto boundary = GrantRequest(); boundary["ExpectedRevision"] = Json::parse("18446744073709551613");
        Check(NanaBox::HcsVmGroupFiles::Parse(boundary).ExpectedRevision == UINT64_MAX - 2,
            "last revision with two-step ledger capacity is accepted");
        for (auto revision : {Json::parse("18446744073709551614"), Json::parse("18446744073709551615")})
        {
            auto value = GrantRequest(); value["ExpectedRevision"] = revision;
            Reject("revision without two-step ledger headroom is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        }
    }

    void SourcePathAndFileIdentitySyntaxAreChecked()
    {
        auto value = CreateRequest(); value["SourceFilePath"] = "C:\\Data\\..\\disk.vhdx";
        Reject("parent traversal path is rejected syntactically", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = CreateRequest(); value["SourceFilePath"] = "\\\\server\\share\\disk.vhdx";
        Reject("UNC path is rejected syntactically", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = CreateRequest(); value["SourceFilePath"] = "C:\\Data\\NUL.vhdx";
        Reject("reserved device component is rejected syntactically", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        value = CreateRequest(); value["SourceFilePath"] = "C:\\Data\\disk.vhdx:stream";
        Reject("alternate data stream syntax is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(value); });
        for (auto identity : {"", "x", "0123:0123456789abcdef0123456789abcdef", "123:0123456789ABCDEF0123456789abcdef"})
        {
            auto request = GrantRequest(); request["ExpectedFileIdentity"] = identity;
            Reject("malformed file identity witness is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(request); });
        }
    }

    void AclShapeAndRawAceConsistencyAreChecked()
    {
        auto request = GrantRequest();
        auto acl = request["ExpectedAclFingerprint"];
        acl["Aces"] = Json::array({{{"Type", 0}, {"Flags", 0}, {"Mask", 2032127}, {"Sid", Owner},
            {"Bytes", "00001800ff011f0001020000000000052000000020020000"}}});
        request["ExpectedAclFingerprint"] = acl;
        Check(NanaBox::HcsVmGroupFiles::Parse(request).ExpectedAclFingerprint.at("Aces").size() == 1,
            "consistent raw ACE fingerprint is accepted as pure data");

        auto bad = GrantRequest(); bad["ExpectedAclFingerprint"]["Unexpected"] = true;
        Reject("unknown ACL fingerprint field is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
        bad = GrantRequest(); bad["ExpectedAclFingerprint"]["Control"] = true;
        Reject("Boolean ACL control value is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
        bad = GrantRequest();
        bad["ExpectedAclFingerprint"]["Aces"] = Json::array();
        for (int i = 0; i < 65; ++i) bad["ExpectedAclFingerprint"]["Aces"].push_back(Json::object());
        Reject("ACL fingerprint with more than 64 ACEs is rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
        bad = GrantRequest();
        bad["ExpectedAclFingerprint"]["Aces"] = Json::array({{{"Type", 0}, {"Flags", 0}, {"Mask", 2032127}, {"Sid", "S-1-5-18"},
            {"Bytes", "00001800ff011f0001020000000000052000000020020000"}}});
        Reject("ACE SID bytes disagreeing with declared SID are rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
        bad = GrantRequest(); bad["ExpectedAclFingerprint"]["Aces"] = Json::array({{{"Type", 0}, {"Flags", 0}, {"Mask", 1}, {"Sid", Owner},
            {"Bytes", "00001800ff011f0001020000000000052000000020020000"}}});
        Reject("ACE mask bytes disagreeing with declared mask are rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
        bad = GrantRequest(); bad["ExpectedAclFingerprint"]["Aces"] = Json::array({{{"Type", 0}, {"Flags", 0}, {"Mask", 2032127}, {"Sid", Owner},
            {"Bytes", "00001800ff011f000102000000000005200000002002000"}}});
        Reject("truncated ACE raw bytes are rejected", [&] { (void)NanaBox::HcsVmGroupFiles::Parse(bad); });
    }
}

int main()
{
    AllActionsHavePurePositiveFixtures();
    ActionsRejectUnknownFieldsAndInvalidScope();
    SidAndGuidSyntaxIsChecked();
    ConfirmationAndRevisionBoundariesAreChecked();
    SourcePathAndFileIdentitySyntaxAreChecked();
    AclShapeAndRawAceConsistencyAreChecked();
    std::cout << Checks << " HcsVmGroupFileAccessRequest Parse checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
