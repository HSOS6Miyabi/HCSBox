// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <winrt/base.h>
#include "HcsMigrationRequest.h"
#include <iostream>
#include <stdexcept>

namespace
{
    using NanaBox::HcsMigration::Action;
    using NanaBox::HcsMigration::Json;
    using NanaBox::HcsMigration::Parse;
    int Checks = 0;
    int Failures = 0;

    void Check(bool condition, char const* name)
    {
        ++Checks;
        if (condition) return;
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }

    template<class F> bool Rejects(F&& operation)
    {
        try { operation(); return false; }
        catch (...) { return true; }
    }

    Json Base(char const* action = "Start")
    {
        return {{"Version", 1}, {"Action", action},
            {"ExpectedRuntimeId", "7f4a218b-b4a4-46d9-8f62-bfb908709124"},
            {"SessionId", "e8b0c8a4-e030-48f0-99a4-f07a1d2d9d4f"},
            {"RequestId", "38b5f47f-a15c-4ff8-9cf0-f6e151142680"},
            {"TargetId", "dbd9f1ad-7e81-48d9-93e9-0a560f213e20"},
            {"ExpectedRevision", 41}, {"ExpectedPhase", "Initialized"},
            {"RequireConfirmation", true}};
    }

    Json ReadOnly(char const* action)
    {
        return {{"Version", 1}, {"Action", action},
            {"ExpectedRuntimeId", "7f4a218b-b4a4-46d9-8f62-bfb908709124"}};
    }

    void AcceptsValidRequests()
    {
        auto parsed = Parse(Base());
        Check(parsed.Operation == Action::Start, "Start action parsed");
        Check(parsed.RuntimeId == "7f4a218b-b4a4-46d9-8f62-bfb908709124", "runtime ID preserved");
        Check(parsed.SessionId == "e8b0c8a4-e030-48f0-99a4-f07a1d2d9d4f", "session ID preserved");
        Check(parsed.RequestId == "38b5f47f-a15c-4ff8-9cf0-f6e151142680", "operation/request ID preserved");
        Check(parsed.TargetId == "dbd9f1ad-7e81-48d9-93e9-0a560f213e20", "target ID preserved");
        Check(parsed.ExpectedRevision == 41 && parsed.ExpectedPhase == "Initialized", "revision and phase preserved");
        Check(parsed.Confirmed, "explicit confirmation recorded");

        auto zeroRevision = Base("Initialize");
        zeroRevision["ExpectedRevision"] = Json::number_unsigned_t(0);
        Check(Parse(zeroRevision).ExpectedRevision == 0, "zero initial revision accepted");

        auto inspect = Parse(ReadOnly("Inspect"));
        Check(inspect.Operation == Action::Inspect && !inspect.Confirmed, "Inspect does not require mutation confirmation");
        auto plan = Parse(ReadOnly("Plan"));
        Check(plan.Operation == Action::Plan && !plan.Confirmed, "Plan does not require mutation confirmation");
    }

    void RejectsInvalidTargetAndIds()
    {
        auto value = Base(); value["TargetId"] = "not-a-guid";
        Check(Rejects([&] { (void)Parse(value); }), "malformed target rejected");
        value = Base(); value["TargetId"] = "00000000-0000-0000-0000-000000000000";
        Check(Rejects([&] { (void)Parse(value); }), "zero target rejected");
        value = Base(); value["ExpectedRuntimeId"] = "not-a-guid";
        Check(Rejects([&] { (void)Parse(value); }), "malformed runtime ID rejected");
        value = Base(); value["SessionId"] = "not-a-guid";
        Check(Rejects([&] { (void)Parse(value); }), "malformed session ID rejected");
        value = Base(); value["RequestId"] = "not-a-guid";
        Check(Rejects([&] { (void)Parse(value); }), "malformed request/operation ID rejected");
    }

    void RejectsMissingOrFalseConfirmation()
    {
        auto value = Base(); value["RequireConfirmation"] = false;
        Check(Rejects([&] { (void)Parse(value); }), "false confirmation rejected");
        value = Base(); value.erase("RequireConfirmation");
        Check(Rejects([&] { (void)Parse(value); }), "missing confirmation rejected");
        value = Base(); value["RequireConfirmation"] = "true";
        Check(Rejects([&] { (void)Parse(value); }), "non-boolean confirmation rejected");
    }

    void RejectsInvalidRevision()
    {
        auto value = Base(); value["ExpectedRevision"] = -1;
        Check(Rejects([&] { (void)Parse(value); }), "negative revision rejected");
        value = Base(); value["ExpectedRevision"] = true;
        Check(Rejects([&] { (void)Parse(value); }), "boolean revision rejected");
        value = Base(); value["ExpectedRevision"] = 4.5;
        Check(Rejects([&] { (void)Parse(value); }), "fractional revision rejected");
        value = Base(); value["ExpectedRevision"] = "41";
        Check(Rejects([&] { (void)Parse(value); }), "string revision rejected");
        value = Base(); value["ExpectedRevision"] = Json::parse("18446744073709551616");
        Check(Rejects([&] { (void)Parse(value); }), "revision beyond uint64 rejected");
    }

    void RejectsUnknownAndUnboundedFields()
    {
        auto value = Base(); value["Password"] = "secret";
        Check(Rejects([&] { (void)Parse(value); }), "unknown credentials field rejected");
        value = Base(); value["NativeOptions"] = Json::object();
        Check(Rejects([&] { (void)Parse(value); }), "caller-selected native options rejected");
        value = Base(); value["TargetPath"] = "C:\\sensitive";
        Check(Rejects([&] { (void)Parse(value); }), "caller-selected target path rejected");
        value = Base(); value["ExpectedPhase"] = std::string(65, 'x');
        Check(Rejects([&] { (void)Parse(value); }), "overlong phase rejected");
        value = Base(); value["Unexpected"] = 1;
        Check(Rejects([&] { (void)Parse(value); }), "unknown field rejected");
        value = Base(); value["Action"] = "Unknown";
        Check(Rejects([&] { (void)Parse(value); }), "unknown action rejected");
        value = Base(); value["Version"] = 2;
        Check(Rejects([&] { (void)Parse(value); }), "unknown version rejected");
        value = ReadOnly("Inspect"); value["SessionId"] = "e8b0c8a4-e030-48f0-99a4-f07a1d2d9d4f";
        Check(Rejects([&] { (void)Parse(value); }), "extra mutation-only field rejected for Inspect");
    }
}

int main()
{
    AcceptsValidRequests();
    RejectsInvalidTargetAndIds();
    RejectsMissingOrFalseConfirmation();
    RejectsInvalidRevision();
    RejectsUnknownAndUnboundedFields();
    std::cout << "Checks: " << Checks << ", failures: " << Failures << '\n';
    return Failures ? 1 : 0;
}
