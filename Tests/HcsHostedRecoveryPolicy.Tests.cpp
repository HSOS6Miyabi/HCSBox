// Compile anywhere: g++ -std=c++17 -Wall -Wextra -Werror Tests/HcsHostedRecoveryPolicy.Tests.cpp
#include "../NanaBox/HcsHostedRecoveryPolicy.h"
#include <iostream>

using namespace NanaBox::HostedSystems;

int main()
{
    using R = RecoveryObservation;
    unsigned checks = 0, failures = 0;
    auto check = [&](bool pass, char const* why)
    { ++checks; if (!pass) { ++failures; std::cerr << "FAIL: " << why << '\n'; } };
    check(ClassifyHostedRecovery("Stop","Released",true)==R::AlreadyReleased,"durable stop release recovered");
    check(ClassifyHostedRecovery("Delete","Released",true)==R::AlreadyReleased,"durable delete release recovered");
    check(ClassifyHostedRecovery("Stop","Released",false)==R::Conflict,"live child contradicts release");
    check(ClassifyHostedRecovery("Create","Released",true)==R::Conflict,"create cannot have released resources");
    check(ClassifyHostedRecovery("Create","Pending",true)==R::Uncertain,"unacknowledged create can complete late");
    check(ClassifyHostedRecovery("Create","Uncertain",true)==R::Uncertain,"unknown create remains fenced");
    check(ClassifyHostedRecovery("Create","Uncertain",false)==R::Live,"exact live child is fresh evidence");
    check(ClassifyHostedRecovery("Create","Live",true)==R::Absent,"acknowledged create can be observed exited");
    check(ClassifyHostedRecovery("Start","Live",false)==R::Live,"outer catalog retry after acknowledged start");
    check(ClassifyHostedRecovery("Delete","Absent",true)==R::Absent,"absence is not cleanup evidence");
    check(ClassifyHostedRecovery("Stop","Absent",false)==R::Conflict,"previously absent incarnation cannot reappear silently");
    check(ClassifyHostedRecovery("Attach","Uncertain",true)==R::Absent,"non-create absence is only observation");
    check(ClassifyHostedRecovery("Other","Live",true)==R::Conflict,"unknown operation fails closed");
    check(ClassifyHostedRecovery("Stop","Other",true)==R::Conflict,"unknown phase fails closed");
    check(CanResumeHostedRelease("Stop","Pending"),"resume exact pending stop cleanup");
    check(CanResumeHostedRelease("Delete","Uncertain"),"resume exact uncertain delete cleanup");
    check(CanResumeHostedRelease("Stop","Cleaning"),"resume exact known provider cleanup");
    check(ClassifyHostedRecovery("Stop","Cleaning",false)==R::Conflict,"provider work does not permit live child adoption");
    check(ClassifyHostedRecovery("Delete","Cleaning",true)==R::CleanupPending,"absence cannot retire partial cleanup");
    check(ClassifyHostedRecovery("Delete","Pending",false)==R::Conflict,"Delete cannot reconcile a live child as safe");
    check(!CanResumeHostedRelease("Start","Pending"),"start is not authorized to release");
    check(!CanResumeHostedRelease("Create","Uncertain"),"create is not authorized to release");
    check(!CanResumeHostedRelease("Stop","Released"),"completed receipt is read back, not replayed");
    check(!CanResumeHostedRelease("Stop","Absent"),"settled absence is not an in-flight cleanup transaction");
    auto evidence = [&](std::string_view action, std::string_view phase, bool absent,
        std::string_view expected, bool attention)
    {
        auto status=DescribeHostedAttachment(action,phase,absent);
        check(expected==status.Evidence && attention==status.NeedsAttention,status.Evidence);
    };
    evidence("Create","Pending",true,"CreationOutcomeUnverified",true);
    evidence("Create","Uncertain",false,"IntentUnsettled",true);
    evidence("Stop","Cleaning",true,"CleanupIncomplete",true);
    evidence("Stop","Cleaning",false,"ObservationConflict",true);
    evidence("Attach","Absent",true,"ChildAbsentReleaseUnproven",true);
    evidence("Attach","Pending",false,"ObservationConflict",true);
    evidence("Create","Live",false,"ChildPresent",false);
    evidence("Create","Live",true,"ChildAbsentReleaseUnproven",true);
    evidence("Stop","Released",true,"ReleaseRecorded",false);
    evidence("Stop","Released",false,"ObservationConflict",true);
    evidence("Delete","Pending",false,"ObservationConflict",true);
    using P = HostedStartPreview;
    check(PreviewHostedStart("Created","Created",false,"ChildPresent")==P::StartExisting,"exact created child starts in place");
    check(PreviewHostedStart("Running","Running",false,"ChildPresent")==P::AlreadyRunning,"exact running child needs no submission");
    check(PreviewHostedStart("Registered","",true,"NoCurrentAttachmentRecorded")==P::CreateThenStart,"new registration previews create then start");
    check(PreviewHostedStart("Stopped","",true,"ReleaseRecorded")==P::CreateThenStart,"stopped child needs durable release");
    check(PreviewHostedStart("Stopped","",true,"NoCurrentAttachmentRecorded")==P::Unverified,"missing row is not release evidence");
    check(PreviewHostedStart("Stopped","",true,"CleanupIncomplete")==P::Unverified,"partial release cannot preview creation");
    check(PreviewHostedStart("Created","Running",false,"ChildPresent")==P::Unverified,"native/catalog state disagreement");
    check(PreviewHostedStart("Running","",true,"ChildAbsentReleaseUnproven")==P::Unverified,"absent running child is not running");
    check(PreviewHostedStart("Created","Created",false,"BindingUnverified")==P::Unverified,"exact state alone is insufficient");
    check(PreviewHostedStart("Pending","",true,"CreationOutcomeUnverified")==P::Unverified,"uncertain creation must not retry");
    std::cout << "Hosted dependency recovery: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
