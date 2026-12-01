#include "HcsMigrationStartFence.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0;
    int Failures = 0;
    constexpr char Namespace[] = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char Kernel[] = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    constexpr char Epoch[] = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";

    void Check(bool value, char const* name)
    {
        ++Checks;
        if (value) return;
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }

    template<class Action>
    bool Rejects(Action&& action)
    {
        try { action(); }
        catch (...) { return true; }
        return false;
    }

    Json Session(std::string phase = "Idle", bool nativeSubmitted = false,
        std::string action = {}, std::string next = {}, std::uint64_t result = 0,
        std::string ns = Namespace, std::string kernel = Kernel, std::string epoch = Epoch,
        unsigned id = 1)
    {
        auto suffix = std::to_string(id);
        return {{"SessionId", "11111111-1111-4111-8111-" + std::string(12 - suffix.size(), '0') + suffix},
            {"TargetId", "22222222-2222-4222-8222-" + std::string(12 - suffix.size(), '0') + suffix},
            {"RequestId", "33333333-3333-4333-8333-" + std::string(12 - suffix.size(), '0') + suffix},
            {"SourceRuntimeId", std::move(epoch)}, {"NamespaceId", std::move(ns)},
            {"SourceKernelId", std::move(kernel)}, {"Phase", std::move(phase)},
            {"PendingAction", std::move(action)}, {"NextPhase", std::move(next)},
            {"HResult", result}, {"NativeSubmitted", nativeSubmitted}};
    }

    Json Journal(Json sessions = Json::array())
    {
        return {{"Version", 1}, {"Revision", 1}, {"Sessions", std::move(sessions)}};
    }

    bool Fenced(Json const& journal, std::string const& ns = Namespace, std::string const& kernel = Kernel)
    {
        return NanaBox::HcsMigration::SourceStartFenced(journal, ns, kernel);
    }

    void EmptyJournalAndEpochFence()
    {
        Check(!Fenced(Journal()), "empty session journal leaves source start available");
        Check(!Fenced(Journal(Json::array({Session("Completed", true, "CommitTarget", "Completed", 0,
            "another-namespace", Kernel)})), Namespace, Kernel),
            "different namespace does not fence this source identity");
        Check(!Fenced(Journal(Json::array({Session("Completed", true, "CommitTarget", "Completed", 0,
            Namespace, "another-kernel")})), Namespace, Kernel),
            "different kernel identity does not fence this namespace");
        Check(Fenced(Journal(Json::array({Session("Completed", true, "CommitTarget", "Completed", 0,
            "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA", "BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB",
            "CCCCCCCC-CCCC-4CCC-8CCC-CCCCCCCCCCCC")}))),
            "ASCII case-folding matches equivalent namespace, kernel and runtime identities");
    }

    void ActiveAndTerminalPhasesFence()
    {
        for (auto const* phase : {"Intent", "Pending", "Uncertain", "SourceStopped", "Completed",
            "TargetCommitIntent", "TargetCommitUncertain", "TargetActivating", "Initialized", "Started",
            "Transferred", "RecoveryFinalized"})
        {
            auto entry = Session(phase, false, "", "", 0, Namespace, Kernel, Epoch, 2);
            Check(Fenced(Journal(Json::array({entry}))), "matching source identity is fenced by any nonterminal/committed phase");
        }
    }

    void IdleAndRecoveredRequireExactProof()
    {
        Check(!Fenced(Journal(Json::array({Session("Idle", false, "", "", 0)}))),
            "only a clean never-submitted Idle record is non-fencing");
        Check(Fenced(Journal(Json::array({Session("Idle", true, "", "", 0)}))),
            "Idle with NativeSubmitted=true remains fenced");
        Check(Fenced(Journal(Json::array({Session("Idle", false, "Start", "", 0)}))),
            "Idle with a pending action remains fenced");
        Check(Fenced(Journal(Json::array({Session("Idle", false, "", "Started", 0)}))),
            "Idle with a next phase remains fenced");
        Check(Fenced(Journal(Json::array({Session("Idle", false, "", "", 5)}))),
            "Idle with a nonzero HRESULT remains fenced");

        Check(!Fenced(Journal(Json::array({Session("Recovered", true, "ResumeRecovered", "Recovered", 0)}))),
            "only completed ResumeRecovered evidence releases a source fence");
        Check(Fenced(Journal(Json::array({Session("Recovered", false, "ResumeRecovered", "Recovered", 0)}))),
            "Recovered without NativeSubmitted proof remains fenced");
        Check(Fenced(Journal(Json::array({Session("Recovered", true, "Recover", "Recovered", 0)}))),
            "Recovered with the wrong action remains fenced");
        Check(Fenced(Journal(Json::array({Session("Recovered", true, "ResumeRecovered", "Pending", 0)}))),
            "Recovered with the wrong NextPhase remains fenced");
        Check(Fenced(Journal(Json::array({Session("Recovered", true, "ResumeRecovered", "Recovered", 5)}))),
            "Recovered with a failed HRESULT remains fenced");
    }

    void CorruptJournalFailsClosed()
    {
        Check(Rejects([&] { (void)Fenced(Json::array()); }), "non-object root journal fails closed");
        auto unknownRoot = Journal(); unknownRoot["Unknown"] = 1;
        Check(Rejects([&] { (void)Fenced(unknownRoot); }), "unknown root schema field fails closed");
        auto wrongVersion = Journal(); wrongVersion["Version"] = 2;
        Check(Rejects([&] { (void)Fenced(wrongVersion); }), "unsupported journal version fails closed");
        auto unknownPhase = Journal(Json::array({Session("FuturePhase")}));
        Check(Rejects([&] { (void)Fenced(unknownPhase); }), "unknown session phase fails closed");
        auto missingField = Journal(Json::array({Session()})); missingField["Sessions"][0].erase("HResult");
        Check(Rejects([&] { (void)Fenced(missingField); }), "missing session schema field fails closed");
        auto badAction = Journal(Json::array({Session("Pending", true, "FutureAction")}));
        Check(Rejects([&] { (void)Fenced(badAction); }), "unknown pending action fails closed");
        auto badId = Journal(Json::array({Session("Pending", true)})); badId["Sessions"][0]["SourceRuntimeId"] = "not-a-guid";
        Check(Rejects([&] { (void)Fenced(badId); }), "malformed source runtime identity fails closed");
        auto negativeResult = Journal(Json::array({Session()})); negativeResult["Sessions"][0]["HResult"] = -1;
        Check(Rejects([&] { (void)Fenced(negativeResult); }), "negative HRESULT fails closed");
        auto duplicate = Session("Intent", true, "Start", "Started", 0, Namespace, Kernel, Epoch, 3);
        Check(Rejects([&] { (void)Fenced(Journal(Json::array({Session("Pending", true), duplicate}))); }),
            "duplicate normalized session epoch fails closed");
        Json tooMany = Json::array();
        for (unsigned i = 0; i < 257; ++i)
            tooMany.push_back(Session("Idle", false, "", "", 0, "other-namespace", Kernel,
                "dddddddd-dddd-4ddd-8ddd-" + std::string(12 - std::to_string(i + 1).size(), '0') + std::to_string(i + 1), i + 1));
        Check(Rejects([&] { (void)Fenced(Journal(std::move(tooMany))); }), "session count above the bound fails closed");
    }
}

int main()
{
    try
    {
        EmptyJournalAndEpochFence();
        ActiveAndTerminalPhasesFence();
        IdleAndRecoveredRequireExactProof();
        CorruptJournalFailsClosed();
    }
    catch (std::exception const& error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED: " << error.what() << '\n';
    }
    std::cout << "HCS migration source-start fence checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
