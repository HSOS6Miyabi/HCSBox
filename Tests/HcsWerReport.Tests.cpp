// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcsWerReport.h"

#include <iostream>
#include <string_view>
#include <vector>

namespace
{
    using Clock = std::chrono::steady_clock;
    using Json = nlohmann::json;
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Value, std::string_view Name)
    {
        ++Checks;
        if (!Value) { ++Failures; std::cerr << "FAIL " << Name << '\n'; }
    }

    template<typename F>
    bool Throws(F&& Action)
    {
        try { Action(); }
        catch (...) { return true; }
        return false;
    }

    constexpr char const* Runtime = "7efbde62-2e81-4e34-90ac-25d9f7a96f81";
    constexpr char const* RequestOne = "cffc88b6-21d8-4f40-9c9c-66da002504a1";
    constexpr char const* RequestTwo = "746d2955-b40c-4b6f-8c5c-cb337ee3707c";

    Json Plan()
    {
        return {{"Version", 1}, {"Action", "HcsWerReportPlan"}, {"RuntimeId", Runtime}};
    }

    Json SubmitRequest(std::string Action, std::string const& Report, std::string const& Request, std::uint64_t Revision)
    {
        return {{"Version", 1}, {"Action", std::move(Action)}, {"RuntimeId", Runtime},
            {"ExpectedRevision", Revision}, {"ReportId", Report}, {"RequestId", Request}, {"Confirm", true}};
    }

    std::wstring Event(char const* System = "kernel-a", char const* Extra = "")
    {
        std::string value = "{\"SystemId\":\"" + std::string(System) + "\",\"CrashParameters\":[1,2,3]";
        if (*Extra) value += "," + std::string(Extra);
        value += "}";
        return std::wstring(value.begin(), value.end());
    }

    struct Fixture
    {
        Clock::time_point Now{std::chrono::seconds(100)};
        bool IsAvailable = true;
        HRESULT SubmitResult = S_OK;
        unsigned SubmitCount = 0;
        std::wstring Submitted;
        NanaBox::HcsWerReports::OwnerReport Owner;

        explicit Fixture(std::string kernel = "kernel-a", std::string runtime = Runtime)
            : Owner(std::move(kernel), std::move(runtime), Dependencies())
        {
        }

        NanaBox::HcsWerReports::Dependencies Dependencies()
        {
            NanaBox::HcsWerReports::Dependencies value;
            value.Now = [this] { return Now; };
            value.Available = [this] { return IsAvailable; };
            value.Submit = [this](std::wstring const& document)
            {
                ++SubmitCount;
                Submitted = document;
                return SubmitResult;
            };
            return value;
        }
    };

    std::string ReportId(Json const& plan)
    {
        return plan.at("ReportId").get<std::string>();
    }

    std::uint64_t Revision(Json const& plan)
    {
        return plan.at("Revision").get<std::uint64_t>();
    }
}

int main()
{
    using namespace NanaBox::HcsWerReports;

    // Parser contract: exact identity-bound schema and explicit confirmation.
    Check(!Throws([] { ValidateRequest(Plan()); }), "valid plan request accepted");
    auto submit = SubmitRequest("HcsSubmitWerReport", RequestOne, RequestTwo, 1);
    Check(!Throws([&] { ValidateRequest(submit); }), "confirmed submission request accepted");
    auto unconfirmed = submit; unconfirmed["Confirm"] = false;
    Check(Throws([&] { ValidateRequest(unconfirmed); }), "unconfirmed request rejected");
    auto unknown = Plan(); unknown["Document"] = "untrusted payload";
    Check(Throws([&] { ValidateRequest(unknown); }), "IPC report document rejected");
    auto badEpoch = Plan(); badEpoch["RuntimeId"] = RequestOne;
    Check(!Throws([&] { ValidateRequest(badEpoch); }), "well-formed alternate epoch parses before owner binding");

    // A single initiated notification opens a bounded 30 second grace window.
    Fixture grace;
    grace.Owner.ObserveInitiated();
    auto initial = grace.Owner.Execute(Plan());
    Check(initial["WaitingForCrashReport"] == true && initial["CrashReportGraceSeconds"] == 30, "initiated report window is exposed");
    Check(grace.Owner.HasRetainedReport(), "grace period retains pending runtime after exit");
    grace.Now += std::chrono::seconds(20);
    grace.Owner.ObserveInitiated();
    grace.Now += std::chrono::seconds(9);
    Check(grace.Owner.Execute(Plan())["WaitingForCrashReport"] == true, "repeated initiation does not shorten grace");
    grace.Now += std::chrono::seconds(2);
    Check(grace.Owner.Execute(Plan())["WaitingForCrashReport"] == false, "grace expires at its original deadline");
    Check(!grace.Owner.HasRetainedReport(), "expired empty grace is no longer retained");
    grace.Owner.Observe(winrt::hstring(L"{\"SystemId\":\"other-kernel\",\"CrashParameters\":[]}"));
    Check(grace.Owner.Execute(Plan())["ReportAvailable"] == false, "foreign system crash event is ignored");
    auto actualEvent = Event();
    grace.Owner.Observe(winrt::hstring(actualEvent));
    auto arrived = grace.Owner.Execute(Plan());
    auto stableReport = ReportId(arrived);
    Check(arrived["ReportAvailable"] == true && arrived["Revision"] == 1, "genuine matching event creates one retained report");
    Check(grace.Owner.HasRetainedReport(), "report remains retained after crash event arrives");
    grace.Owner.ObserveInitiated();
    grace.Now += std::chrono::seconds(31);
    Check(grace.Owner.HasRetainedReport(), "report is retained beyond grace after event arrival");
    grace.Owner.Observe(winrt::hstring(actualEvent));
    auto duplicateEvent = grace.Owner.Execute(Plan());
    Check(duplicateEvent["Revision"] == 1 && ReportId(duplicateEvent) == stableReport, "duplicate crash event does not create a new revision or report id");

    // Dump metadata is accepted only after its final phase is complete.
    Fixture dump;
    dump.Owner.Observe(winrt::hstring(L"{\"SystemId\":\"kernel-a\",\"WindowsCrashInfo\":{\"DumpFile\":\"C:\\\\dump.dmp\",\"FinalPhase\":\"Writing\"}}"));
    Check(dump.Owner.Execute(Plan())["ReportAvailable"] == false, "incomplete dump event is ignored");
    dump.Owner.Observe(winrt::hstring(L"{\"SystemId\":\"kernel-a\",\"WindowsCrashInfo\":{\"DumpFile\":\"C:\\\\dump.dmp\",\"FinalPhase\":\"Complete\"},\"CrashLog\":{}}"));
    auto dumpPlan = dump.Owner.Execute(Plan());
    Check(dumpPlan["ContainsMemoryDump"] == true && dumpPlan["ContainsGuestLog"] == true, "complete dump and guest-log presence are reported");

    // An unavailable export prevents Submit but permits explicit local dismiss.
    Fixture unavailable;
    unavailable.IsAvailable = false;
    unavailable.Owner.Observe(winrt::hstring(Event()));
    auto unsupportedPlan = unavailable.Owner.Execute(Plan());
    Check(unsupportedPlan["Available"] == false && unsupportedPlan["CanSubmit"] == false, "unavailable WER export disables submission");
    auto unsupportedRequest = SubmitRequest("HcsSubmitWerReport", ReportId(unsupportedPlan), RequestOne, Revision(unsupportedPlan));
    Check(Throws([&] { (void)unavailable.Owner.Execute(unsupportedRequest); }), "unsupported submission is rejected");
    Check(unavailable.SubmitCount == 0, "unsupported path never calls injected submit");
    auto dismissRequest = SubmitRequest("HcsDismissWerReport", ReportId(unsupportedPlan), RequestTwo, Revision(unsupportedPlan));
    auto dismissed = unavailable.Owner.Execute(dismissRequest);
    Check(dismissed["Dismissed"] == true && dismissed["Attempted"] == false, "explicit dismiss consumes without native submission");
    Check(unavailable.SubmitCount == 0, "dismiss does not call submit backend");
    auto duplicateDismiss = unavailable.Owner.Execute(dismissRequest);
    Check(duplicateDismiss["Duplicate"] == true, "same dismiss request returns saved receipt");
    unavailable.Owner.Observe(winrt::hstring(Event()));
    Check(unavailable.Owner.Execute(Plan())["ReportAvailable"] == false, "dismissed report fingerprint cannot re-arm");

    // A failing Submit call is consumed before invocation and never retried.
    Fixture failing;
    failing.SubmitResult = E_FAIL;
    failing.Owner.Observe(winrt::hstring(Event()));
    auto failingPlan = failing.Owner.Execute(Plan());
    auto failedRequest = SubmitRequest("HcsSubmitWerReport", ReportId(failingPlan), RequestOne, Revision(failingPlan));
    auto failedReceipt = failing.Owner.Execute(failedRequest);
    Check(failedReceipt["Attempted"] == true && failedReceipt["Completed"] == true && failedReceipt["Success"] == false, "native failure receipt is final and explicit");
    Check(failing.SubmitCount == 1 && !failing.Submitted.empty(), "fake submit receives retained report once");
    Check(!failing.Owner.HasRetainedReport(), "attempted report is not offered as pending");
    auto duplicateReceipt = failing.Owner.Execute(failedRequest);
    Check(duplicateReceipt["Duplicate"] == true && failing.SubmitCount == 1, "duplicate request id returns receipt without retry");
    auto changedDuplicate = failedRequest; changedDuplicate["ExpectedRevision"] = Revision(failing.Owner.Execute(Plan()));
    Check(Throws([&] { (void)failing.Owner.Execute(changedDuplicate); }), "reused request id with changed payload is rejected");
    auto retryWithNewId = SubmitRequest("HcsSubmitWerReport", ReportId(failingPlan), RequestTwo, Revision(failing.Owner.Execute(Plan())));
    Check(Throws([&] { (void)failing.Owner.Execute(retryWithNewId); }), "new request id cannot retry consumed report");
    Check(failing.SubmitCount == 1, "failed submit is never repeated");
    failing.Owner.Observe(winrt::hstring(Event()));
    auto consumedPlan = failing.Owner.Execute(Plan());
    Check(consumedPlan["ReportAvailable"] == true && consumedPlan["CanSubmit"] == false &&
        ReportId(consumedPlan) == ReportId(failingPlan), "same failed report event preserves its identity without re-arming submission");

    // Success is acceptance by WER, not proof of delivery; epoch and revision stay bound.
    Fixture successful;
    successful.Owner.Observe(winrt::hstring(Event()));
    auto successPlan = successful.Owner.Execute(Plan());
    auto successRequest = SubmitRequest("HcsSubmitWerReport", ReportId(successPlan), RequestOne, Revision(successPlan));
    auto success = successful.Owner.Execute(successRequest);
    Check(success["Success"] == true && success["DeliveryConfirmed"] == false, "successful API response is distinguished from delivery");
    Check(successful.SubmitCount == 1, "successful submission invokes fake backend once");
    Check(successful.Owner.Execute(successRequest)["Duplicate"] == true && successful.SubmitCount == 1, "successful duplicate request returns receipt without retry");
    auto staleEpoch = successRequest; staleEpoch["RuntimeId"] = RequestTwo; staleEpoch["RequestId"] = RequestTwo;
    Check(Throws([&] { (void)successful.Owner.Execute(staleEpoch); }), "wrong runtime epoch is rejected");
    auto staleRevision = successRequest; staleRevision["RequestId"] = RequestTwo; staleRevision["ExpectedRevision"] = 99;
    Check(Throws([&] { (void)successful.Owner.Execute(staleRevision); }), "stale report revision is rejected");

    std::cout << Checks << " checks; " << Failures << " failures. All WER calls were injected fakes; no WER, NMI, or HCS call was made.\n";
    return Failures ? 1 : 0;
}
