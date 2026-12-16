// Compile anywhere: g++ -std=c++17 -Wall -Wextra -Werror Tests/HcsHostedRecoveryPolicy.Tests.cpp
#include "../NanaBox/HcsHostedRecoveryPolicy.h"
#include <iostream>
#include <map>
#include <vector>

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
    using M = StagedMountRecovery;
    check(ClassifyStagedMountRecovery("Attach","Absent",true,false)==M::VerifyAndRelease,"pre-create mount can be checked");
    check(ClassifyStagedMountRecovery("Attach","Pending",true,false)==M::VerifyAndRelease,"a missing outer mount acknowledgment still requires exact readback");
    check(ClassifyStagedMountRecovery("Attach","Uncertain",true,false)==M::VerifyAndRelease,"uncertain wrapper still needs a complete storage receipt");
    check(ClassifyStagedMountRecovery("Attach","Absent",false,false)==M::None,"outer Create must be exact and interrupted");
    check(ClassifyStagedMountRecovery("Attach","Absent",true,true)==M::None,"observed runtime prevents pre-create cancellation");
    check(ClassifyStagedMountRecovery("Create","Pending",true,false)==M::None,"native Create intent can never be canceled from absence");
    check(ClassifyStagedMountRecovery("CancelAttach","Cleaning",true,false)==M::ResumeRelease,"retained cleanup resumes by exact receipt");
    check(ClassifyStagedMountRecovery("CancelAttach","Released",true,false)==M::None,"durable release cannot be replayed");
    check(ClassifyHostedRecovery("Attach","Pending",false)==R::Conflict,"native presence contradicts pre-submit staging");
    check(ClassifyHostedRecovery("CancelAttach","Pending",true)==R::CleanupPending,"observing absence does not settle cancellation");
    check(ClassifyHostedRecovery("CancelAttach","Uncertain",false)==R::Conflict,"incomplete cancellation does not adopt a child");
    check(ClassifyHostedRecovery("CancelAttach","Released",true)==R::AlreadyReleased,"durable staged mount release is terminal");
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
    // Mirror the protected container journal, including Begin(Delete) before
    // DeleteNative and Begin(Recover) before an interrupted delete is resumed.
    using Entry = std::map<std::string,std::string>;
    std::vector<Entry> journal;
    auto record = [&](char const* operation, char const* phase, char const* epoch = "child-1")
    { journal.push_back({{"Action",operation},{"Phase",phase},{"Epoch",epoch}}); };
    auto rebound = [&](char const* action = "Stop", char const* phase = "Released", bool cleared = true)
    { return CanReadReboundRelease(action,phase,cleared,"child-1",journal); };
    check(!rebound(),"no parent transition recorded");
    record("Stop","Complete");
    check(!rebound(),"stopping is not a rebind");
    record("Rebind","Complete");
    check(rebound(),"stopped registration keeps its old release after a confirmed rebind");
    check(!rebound("Stop","Cleaning"),"cleanup is tied to the original parent");
    check(!rebound("Stop","Absent"),"absence is not a released mount");
    check(!rebound("Start","Live"),"a live dependency must match the running parent");
    check(!rebound("Create","Released"),"creation is never a release receipt");
    check(!rebound("Stop","Released",false),"a mount receipt must not cross to the new parent");
    check(!CanReadReboundRelease("Stop","Released",true,"child-2",journal),"rebind cannot cross child epochs");
    record("Rebind","Complete");
    check(rebound(),"a second confirmed rebind can retain the same release");
    record("Delete","Pending");
    check(rebound(),"delete preflight sees the completed rebind");
    journal.back()["Phase"]="Uncertain";
    record("Recover","Pending");
    check(rebound(),"interrupted delete may re-check proof without repeating provider effects");
    record("Create","Pending");
    check(!rebound(),"a later creation invalidates earlier transition evidence");
    journal.clear();
    record("Rebind","Pending");
    check(!rebound(),"unconfirmed publication is insufficient");
    record("Recover","Uncertain");
    check(!rebound(),"failed recovery is insufficient");
    record("Recover","Complete");
    check(rebound(),"completed recovery reconciles the already published parent selection");
    record("Delete","Pending");
    check(rebound(),"a reconciled rebind survives delete preflight");
    journal.clear();
    record("Rebind","Pending");
    record("Delete","Uncertain");
    record("Recover","Complete");
    check(!rebound(),"recovering Delete cannot certify an earlier incomplete rebind");
    journal.clear();
    record("Rebind","Complete","old-child");
    record("Recover","Complete");
    check(!rebound(),"recovery cannot adopt a different child epoch");

    std::cout << "Hosted dependency recovery: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
