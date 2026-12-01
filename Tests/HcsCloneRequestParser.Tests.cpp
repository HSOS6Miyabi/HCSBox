// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcsCloneRequest.h"
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    using NanaBox::HcsClones::Action;
    using NanaBox::HcsClones::Json;
    using NanaBox::HcsClones::Parse;
    int Checks = 0;
    int Failures = 0;

    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << '\n';
    }

    template<class F>
    bool Rejects(F&& Operation)
    {
        try { Operation(); return false; }
        catch (...) { return true; }
    }

    Json Base(std::string const& Name)
    {
        return {{"Version", 1}, {"Action", Name},
            {"ExpectedRuntimeId", "7f4a218b-b4a4-46d9-8f62-bfb908709124"}};
    }

    Json Mutating(std::string const& Name = "SaveAsTemplate")
    {
        auto Value = Base(Name);
        Value["RequestId"] = "38b5f47f-a15c-4ff8-9cf0-f6e151142680";
        Value["ExpectedRevision"] = 41;
        Value["ExpectedSourceState"] = "Paused";
        Value["RequireConfirmation"] = true;
        return Value;
    }

    void TestPositiveActions()
    {
        Check(Parse(Base("Plan")).Operation == Action::Plan, "Plan parses without side-effect fields");
        Check(Parse(Base("List")).Operation == Action::List, "List parses without side-effect fields");

        auto Inspect = Base("Inspect");
        Inspect["TemplateId"] = "872527be-7782-44bd-9da1-9da4353980c3";
        auto ParsedInspect = Parse(Inspect);
        Check(ParsedInspect.Operation == Action::Inspect &&
            ParsedInspect.TemplateId == "872527be-7782-44bd-9da1-9da4353980c3",
            "Inspect retains only the canonical template identity");

        auto Save = Parse(Mutating());
        Check(Save.Operation == Action::SaveAsTemplate && Save.Confirmed &&
            Save.ExpectedRevision == 41 && Save.ExpectedState == "Paused" &&
            Save.RequestId == "38b5f47f-a15c-4ff8-9cf0-f6e151142680",
            "SaveAsTemplate preserves explicit confirmation and exact catalog revision");

        auto MaxRevision = Mutating();
        MaxRevision["ExpectedRevision"] = std::numeric_limits<std::uint64_t>::max();
        Check(Parse(MaxRevision).ExpectedRevision == std::numeric_limits<std::uint64_t>::max(),
            "unsigned catalog revision remains exact at the uint64 boundary");

        Check(Parse(Mutating("CloneCreate")).Operation == Action::CloneCreate,
            "typed CloneCreate request parses without invoking HCS");
        Check(Parse(Mutating("PrepareForClone")).Operation == Action::PrepareForClone,
            "typed PrepareForClone request parses without invoking HCS");
    }

    void TestRejectBoundaries()
    {
        auto UnknownAction = Base("StartVm");
        Check(Rejects([&] { (void)Parse(UnknownAction); }), "unknown action is rejected");

        auto WrongVersion = Base("Plan"); WrongVersion["Version"] = 2;
        Check(Rejects([&] { (void)Parse(WrongVersion); }), "unsupported version is rejected");
        auto StringVersion = Base("Plan"); StringVersion["Version"] = "1";
        Check(Rejects([&] { (void)Parse(StringVersion); }), "string version is rejected");
        auto MissingVersion = Base("Plan"); MissingVersion.erase("Version");
        Check(Rejects([&] { (void)Parse(MissingVersion); }), "missing version is rejected");
        Check(Rejects([] { (void)Parse(Json::array()); }), "non-object request is rejected");

        auto ZeroRuntime = Base("Plan"); ZeroRuntime["ExpectedRuntimeId"] = "00000000-0000-0000-0000-000000000000";
        Check(Rejects([&] { (void)Parse(ZeroRuntime); }), "zero runtime identity is rejected");
        auto MissingRuntime = Base("Plan"); MissingRuntime.erase("ExpectedRuntimeId");
        Check(Rejects([&] { (void)Parse(MissingRuntime); }), "missing expected runtime identity is rejected");

        auto Oversized = Base("Plan"); Oversized["Padding"] = std::string(17000, 'x');
        Check(Rejects([&] { (void)Parse(Oversized); }), "request over 16 KiB is rejected");

        for (auto const* Field : {"SourcePath", "TargetPath", "NativeHandle", "GuestConfiguration", "Root"})
        {
            auto Extra = Base("Plan"); Extra[Field] = "caller-controlled";
            Check(Rejects([&] { (void)Parse(Extra); }), "caller-controlled or unknown Plan field is rejected");
        }

        auto MissingTemplate = Base("Inspect");
        Check(Rejects([&] { (void)Parse(MissingTemplate); }), "Inspect requires TemplateId");
        auto ZeroTemplate = Base("Inspect"); ZeroTemplate["TemplateId"] = "00000000-0000-0000-0000-000000000000";
        Check(Rejects([&] { (void)Parse(ZeroTemplate); }), "zero template identity is rejected");
        auto ExtraInspect = Base("Inspect"); ExtraInspect["TemplateId"] = "872527be-7782-44bd-9da1-9da4353980c3";
        ExtraInspect["TargetPath"] = "caller-controlled";
        Check(Rejects([&] { (void)Parse(ExtraInspect); }), "Inspect rejects unknown path fields");

        auto MissingConfirmation = Mutating(); MissingConfirmation.erase("RequireConfirmation");
        Check(Rejects([&] { (void)Parse(MissingConfirmation); }), "mutating action requires explicit confirmation field");
        auto FalseConfirmation = Mutating(); FalseConfirmation["RequireConfirmation"] = false;
        Check(Rejects([&] { (void)Parse(FalseConfirmation); }), "false confirmation is rejected");
        auto StringConfirmation = Mutating(); StringConfirmation["RequireConfirmation"] = "true";
        Check(Rejects([&] { (void)Parse(StringConfirmation); }), "non-boolean confirmation is rejected");

        auto RunningSource = Mutating(); RunningSource["ExpectedSourceState"] = "Running";
        Check(Rejects([&] { (void)Parse(RunningSource); }), "unconfirmed Running pre-state is rejected");
        auto MissingSourceState = Mutating(); MissingSourceState.erase("ExpectedSourceState");
        Check(Rejects([&] { (void)Parse(MissingSourceState); }), "mutating action requires an explicit source state");
        auto NegativeRevision = Mutating(); NegativeRevision["ExpectedRevision"] = -1;
        Check(Rejects([&] { (void)Parse(NegativeRevision); }), "negative revision is rejected");
        auto FractionalRevision = Mutating(); FractionalRevision["ExpectedRevision"] = 41.5;
        Check(Rejects([&] { (void)Parse(FractionalRevision); }), "fractional revision is rejected");
        auto StringRevision = Mutating(); StringRevision["ExpectedRevision"] = "41";
        Check(Rejects([&] { (void)Parse(StringRevision); }), "string revision is rejected");
        auto MissingRevision = Mutating(); MissingRevision.erase("ExpectedRevision");
        Check(Rejects([&] { (void)Parse(MissingRevision); }), "mutating action requires an exact revision");

        auto ZeroRequest = Mutating(); ZeroRequest["RequestId"] = "00000000-0000-0000-0000-000000000000";
        Check(Rejects([&] { (void)Parse(ZeroRequest); }), "zero request nonce is rejected");
        auto MissingRequest = Mutating(); MissingRequest.erase("RequestId");
        Check(Rejects([&] { (void)Parse(MissingRequest); }), "mutating action requires a request nonce");
        auto ExtraMutation = Mutating(); ExtraMutation["SourcePath"] = "caller-controlled";
        Check(Rejects([&] { (void)Parse(ExtraMutation); }), "mutating action rejects caller-selected source paths");
    }
}

int wmain()
{
    TestPositiveActions();
    TestRejectBoundaries();
    std::cout << "HcsCloneRequest parser checks=" << Checks << " failures=" << Failures << '\n';
    return Failures ? 1 : 0;
}
