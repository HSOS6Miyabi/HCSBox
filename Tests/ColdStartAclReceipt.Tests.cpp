// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ColdStartAclReceipt.h"
#ifdef _WIN32
#include "../NanaBox/ColdStartInputs.h"
#endif
#include <iostream>

using namespace NanaBox::DelegatedColdStart;
using namespace NanaBox::DelegatedColdStart::AclEvidence;
namespace
{
int checks=0;
void Expect(bool good,char const* label)
{++checks;if(!good)throw std::runtime_error(label);}
template<class F>bool Reject(F&& f)
{try{f();return false;}catch(...){return true;}}
Ace const admins{"admin bytes","admin",0xffff,false}, reader{"reader bytes","users",1,false};
Ace const vm{"new-vm-bytes","native-observed-sid",7,true}, oldVm{"old-vm-read","native-observed-sid",1,true};
Descriptor const Before{"admin","original raw dacl",4,2,{admins,reader}};
Descriptor const After{"admin","changed raw dacl",4,2,{admins,vm,reader}};
Json const Scope{{"ManagedId","registered-a"},{"NamespaceId","namespace"},{"KernelId","kernel-guid"}};
Binding const Key{"C:\\protected\\disk.vhdx","local-object-id","SCSI",42,ReferenceRole::Disk,2};
struct Disk
{
    Json Value;
    bool FailBefore=false,FailAfter=false;
    unsigned Writes=0;
    auto Reader(){return [this](){return Value;};}
    auto Writer(){return [this](Json const& before,Json const& next)
    {
        if(FailBefore||before!=Value)throw std::runtime_error("no durable write");
        Value=next;++Writes;
        if(FailAfter)throw std::runtime_error("lost write acknowledgment");
    };}
};
}
int main()
{
    Expect(VerifiedDelta(Before,After)==vm.Sid,"exact provider-added explicit ACE");
    Expect(VerifiedDelta(Before,Before).empty(),"a native no-op never authorizes a writer");
    auto a=Before;a.Aces.insert(a.Aces.begin()+1,oldVm);a.RawDacl="already had a VM read";
    Expect(VerifiedDelta(a,After)==vm.Sid,"same observed ACE with increased documented rights");
    auto b=After;b.Aces[1].Mask=0;
    Expect(Reject([&]{(void)VerifiedDelta(a,b);}),"rights removal not grant evidence");
    b=After;b.Aces[1].VmAllow=false;
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"non-VM, inherited or malformed ACE not grant evidence");
    b=After;b.Aces.erase(b.Aces.begin());
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"preserve unrelated existing ACE bytes");
    b=After;std::swap(b.Aces.front(),b.Aces.back());
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"preserve unrelated existing ACE order");
    b=After;b.Aces.push_back(vm);
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"two added ACEs are not attributable");
    b=After;b.Owner="other";
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"owner changes rejected");
    b=After;b.Control=0;
    Expect(Reject([&]{(void)VerifiedDelta(Before,b);}),"DACL protection changes rejected");
    auto duplicate=After;duplicate.Aces.insert(duplicate.Aces.begin()+1,vm);duplicate.RawDacl="duplicated";
    Expect(Reject([&]{(void)VerifiedDelta(After,duplicate);}),"ambiguous duplicate grant rejected");
    Disk disk;Journal active(Scope,disk.Reader(),disk.Writer());
    Expect(!active.Reuse(Key,Before,{}),"first startup does not claim prior permission");
    unsigned nativeInvocations=0;
    disk.FailBefore=true;
    Expect(Reject([&]{active.Begin(Key,Before);++nativeInvocations;})&&nativeInvocations==0&&disk.Value.is_null(),
        "cannot submit privileged mutation before durable intent");
    disk.FailBefore=false;
    Expect(Reject([&]{active.Begin(Key,Before);}),"lost authority fences the in-process journal");
    Journal first(Scope,disk.Reader(),disk.Writer());
    first.Begin(Key,Before);++nativeInvocations;
    Expect(disk.Value.at("Records").at(0).at("Phase")=="Intent","write-ahead intent persisted");
    Journal recovering(Scope,disk.Reader(),disk.Writer());
    Expect(Reject([&]{(void)recovering.Reuse(Key,Before,{});})&&
        Reject([&]{(void)recovering.Reuse(Key,After,vm.Sid);}),"unsettled native or acknowledged-before crash never guessed");
    Expect(Reject([&]{recovering.Begin(Key,Before);}),"uncertain operation never repeated");
    Expect(Reject([&]{first.Confirm(Key,Before,After,"another VM");}),"native observed writer must be exactly the changed account");
    first.Confirm(Key,Before,After,vm.Sid);
    Expect(disk.Value.at("Records").at(0).at("Phase")=="Confirmed","exact post-readback became durable");
    Journal second(Scope,disk.Reader(),disk.Writer());
    Expect(second.Reuse(Key,After,vm.Sid)&&nativeInvocations==1,"protected reboot receipt can reuse exact authority without another grant");
    auto bad=Key;bad.FileId="another-object";
    Expect(Reject([&]{(void)second.Reuse(bad,After,vm.Sid);}),"replacement at same path refused");
    bad=Key;bad.Creation++;
    Expect(Reject([&]{(void)second.Reuse(bad,After,vm.Sid);}),"recycled file identity refused");
    bad=Key;bad.Lun++;
    Expect(Reject([&]{(void)second.Reuse(bad,After,vm.Sid);}),"different native SCSI LUN refused");
    bad=Key;bad.Role=ReferenceRole::Optical;
    Expect(Reject([&]{(void)second.Reuse(bad,After,vm.Sid);}),"different host I/O role refused");
    bad=Key;bad.Path+=".other";
    Expect(!second.Reuse(bad,After,vm.Sid),"permission receipt cannot transfer to another path");
    Expect(Reject([&]{(void)second.Reuse(Key,Before,{});}),"administrator revocation is not silently undone");
    b=After;b.RawDacl="modified externally";
    Expect(Reject([&]{(void)second.Reuse(Key,b,vm.Sid);}),"external ACL change refused");
    Expect(Reject([&]{(void)second.Reuse(Key,After,"other VM");}),"foreign VM writer refused independently of receipt");
    auto other=Scope;other["ManagedId"]="registered-b";
    Expect(Reject([&]{Journal spoof(other,disk.Reader(),disk.Writer());}),"same file cannot transfer across enrollment");
    other=Scope;other["NamespaceId"]="elsewhere";
    Expect(Reject([&]{Journal spoof(other,disk.Reader(),disk.Writer());}),"namespace mismatch refused");
    other=Scope;other["KernelId"]="elsewhere";
    Expect(Reject([&]{Journal spoof(other,disk.Reader(),disk.Writer());}),"kernel identity mismatch refused");
    auto copy=disk.Value;disk.Value=nullptr;
    Expect(Reject([&]{(void)second.Reuse(Key,After,vm.Sid);}),"removed durable authority cannot be reused from a cached copy");
    disk.Value=copy;
    auto damaged=disk;damaged.Value["Records"][0]["Subject"]="spoof";
    Expect(Reject([&]{Journal spoof(Scope,damaged.Reader(),damaged.Writer());}),"durable ACL diff independently revalidated");
    Disk ack;Journal attempt(Scope,ack.Reader(),ack.Writer());attempt.Begin(Key,Before);
    ack.FailAfter=true;
    Expect(Reject([&]{attempt.Confirm(Key,Before,After,vm.Sid);}),"lost confirm acknowledgment stops the worker");
    Expect(Reject([&]{(void)attempt.Reuse(Key,After,vm.Sid);}),"unacknowledged in-process state never granted");
    Journal observed(Scope,ack.Reader(),ack.Writer());
    Expect(observed.Reuse(Key,After,vm.Sid),"restart trusts only positively read exact persisted confirmed receipt");
    Disk ambiguous;Journal lost(Scope,ambiguous.Reader(),ambiguous.Writer());lost.Begin(Key,Before);
    ambiguous.FailBefore=true;
    Expect(Reject([&]{lost.Confirm(Key,Before,After,vm.Sid);}),"failed confirm never erases intent");
    Journal afterLoss(Scope,ambiguous.Reader(),ambiguous.Writer());
    Expect(Reject([&]{(void)afterLoss.Reuse(Key,After,vm.Sid);}),"native success without a durable receipt remains fenced");
    Disk nop;Journal noWriter(Scope,nop.Reader(),nop.Writer());noWriter.Begin(Key,Before);noWriter.Confirm(Key,Before,Before,{});
    Expect(noWriter.Reuse(Key,Before,{})&&Reject([&]{(void)noWriter.Reuse(Key,Before,vm.Sid);}),"no-op receipt cannot authorize a writer");
    std::cout<<checks<<" delegated cold-start ACL checks passed\n";
}
