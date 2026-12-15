// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#ifdef _WIN32
#include <windows.h>
#include <unknwn.h>
#include <objbase.h>
#include <winrt/base.h>
#endif
#include "../NanaBox/HcsMigrationStoragePlan.h"
#ifdef _WIN32
// Compile the actual broker adapter, archive and discovery wiring on the
// supported Windows toolchain. The fixture never opens real storage.
#include "../NanaBox/HcsMigrationStorageGroup.h"
#include "../NanaBox/HcsMigrationStorageReceiptStore.h"
#include "../NanaBox/HcsMigrationStorageProbe.h"
#endif
#include <iostream>

using namespace NanaBox::HcsMigration::StorageGroup;
namespace
{
constexpr char RUNTIME[]="11111111-1111-4111-8111-111111111111";
constexpr char SOURCE_NS[]="22222222-2222-4222-8222-222222222222";
constexpr char SOURCE[]="33333333-3333-4333-8333-333333333333";
constexpr char TARGET[]="44444444-4444-4444-8444-444444444444";
constexpr char TARGET_NS[]="55555555-5555-4555-8555-555555555555";
constexpr char DEST[]="66666666-6666-4666-8666-666666666666";
constexpr char SESSION[]="77777777-7777-4777-8777-777777777777";
constexpr char OP1[]="88888888-8888-4888-8888-888888888888";
constexpr char OP2[]="99999999-9999-4999-8999-999999999999";
constexpr char DISK_ID[]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
Plan::Slot const LUN1{"Controller 0",2}, LUN2{"Controller 0",3};
std::string const Root="C:/private/mirror";
int checks=0,failed=0;
void Check(bool ok,char const* label)
{++checks;if(!ok){++failed;std::cerr<<"FAIL: "<<label<<'\n';}}
template<class F>bool Rejects(F&& f){try{f();return false;}catch(...){return true;}}
File MakeFile(char const* file,std::uint64_t created=6)
{return {"C:/private/vm/"+std::string(file),std::string(file)+"-file-id",created};}
Plan Expected()
{
    Plan p;p.Source={RUNTIME,SOURCE_NS,SOURCE};p.Configuration=MakeFile("vm.7b");
    p.Vmgs=MakeFile("guest.vmgs");p.RuntimeState=MakeFile("runtime.vmrs");p.ConfigurationDigest=std::string(64,'9');
    p.Disks.emplace(LUN2,Disk{"Controller 0",3,{MakeFile("B.vhdx")},4096,DISK_ID,"VHDX"});
    p.Disks.emplace(LUN1,Disk{"Controller 0",2,{MakeFile("A.vhdx")},8192,DISK_ID,"VHDX"});
    return p;
}
Destination const Peer{SESSION,TARGET,TARGET_NS,DEST,13};
Journal::Operations const Operations{{LUN1,OP1},{LUN2,OP2}};
Json Observe(Json const& initial,std::size_t index,std::string phase,std::uint64_t revision)
{
    bool admission=phase=="AdmissionIntent"||phase=="AdmissionFailed";
    bool syncing=phase=="Synchronized",cancelled=phase=="Cancelled", inFlight=syncing||phase=="Mirroring"||
        phase=="CancelIntent"||phase=="Cancelling";
    auto const& member=initial.at("Members").at(index);
    Json evidence=admission?Json(nullptr):Json{{"SourceFileIdentity",member.at("SourceFileIdentity")},
        {"VmStorageConsistencyVerified",false},{"SourceDiskIdentifier",DISK_ID},
        {"IdentityScope","LocalSourceFileOnly"},{"VirtualSize",index?4096:8192},
        {"TargetPath",Root+"/"+member.at("OperationId").get<std::string>()+"/mirror.vhdx"}};
    return {{"Version",1},{"SessionId",SESSION},{"SourceRuntimeId",RUNTIME},{"OperationId",member.at("OperationId")},
        {"SourceFileIdentity",member.at("SourceFileIdentity")},{"SourcePath",member.at("SourcePath")},{"TargetRoot",Root},
        {"Revision",revision},{"Phase",std::move(phase)},{"Outcome",cancelled?"Cancel":""},{"NativeInFlight",inFlight},
        {"JournalUncertain",false},{"NativeStatus",0},{"Current",syncing?100:0},{"Completion",100},
        {"DiskEvidence",std::move(evidence)},{"VmStorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
}
struct Publisher
{
    Json Durable;std::vector<Json> Writes;bool FailBefore=false,FailAfter=false;
    void Commit(Json const& old,Json const& next)
    {
        if(old!=Durable||FailBefore)throw std::runtime_error("CAS/write rejected");
        Durable=next;Writes.push_back(next);
        if(FailAfter)throw std::runtime_error("Lost acknowledgment");
    }
    auto Callback(){return [this](Json const& old,Json const& next){Commit(old,next);};}
};
}
int main()
{
    auto p=Expected();auto scope=p.Describe();auto diagnostic=p.Diagnostic();auto initial=Journal::Initial(p,Peer,Operations,Root);
    Check(scope.at("Disks").at(0).at("Lun")==2&&scope.at("Disks").at(1).at("Lun")==3,"canonical controller/LUN order");
    Check(diagnostic.dump().find("private")==std::string::npos&&diagnostic.dump().find("file-id")==std::string::npos,"public diagnostic redacts local path and ID");
    Check(diagnostic.at("StateCutCaptured")==false&&diagnostic.at("ForwardMigrationEligible")==false,"inventory is not a final cut");
    Check(initial.at("Vmgs")=="NotCaptured"&&initial.at("RuntimeState")=="NotCaptured","both state dependencies mandatory and untransferred");
    auto wrong=p;wrong.Vmgs=wrong.RuntimeState;
    Check(Rejects([&]{wrong.Describe();}),"two distinct state files");
    wrong=p;wrong.Configuration=wrong.Disks.begin()->second.Chain.front();
    Check(Rejects([&]{wrong.Describe();}),"configuration cannot alias disk");
    wrong=p;wrong.Disks.at(LUN2).Chain=wrong.Disks.at(LUN1).Chain;
    Check(Rejects([&]{wrong.Describe();}),"same file identity at two writable LUNs rejected");
    wrong=p;wrong.Disks.at(LUN1).Chain.push_back(wrong.Disks.at(LUN2).Chain.front());
    Check(Rejects([&]{wrong.Describe();}),"writable disk cannot also be another disk's ancestor");
    wrong=p;wrong.Disks.at(LUN1).Chain.push_back(wrong.Disks.at(LUN1).Chain.front());
    Check(Rejects([&]{wrong.Describe();}),"cyclic chain rejected");
    wrong=p;wrong.Source.Runtime="{11111111-1111-4111-8111-111111111111}";
    Check(Rejects([&]{wrong.Describe();}),"source epoch must be canonical");
    wrong=p;wrong.Disks.at(LUN1).Chain.push_back(MakeFile("parent.vhdx"));wrong.Disks.at(LUN2).Chain.push_back(MakeFile("parent.vhdx"));
    Check(wrong.Diagnostic().at("Disks").at(0).at("BackingCount")==2,"shared read-only ancestors observed without permitting activation");
    wrong=p;wrong.Disks.clear();Check(Rejects([&]{wrong.Describe();}),"diskless is not a shortcut");
    wrong=p;wrong.ConfigurationDigest="bad";
    Check(Rejects([&]{wrong.Describe();}),"require exact config digest");
    auto missing=Operations;missing.erase(LUN2);
    Check(Rejects([&]{Journal::Initial(p,Peer,missing,Root);}),"missing operation mapping rejected");
    auto dupe=Operations;dupe[LUN2]=OP1;
    Check(Rejects([&]{Journal::Initial(p,Peer,dupe,Root);}),"same operation ID cannot account for two disks");
    auto peer=Peer;peer.Kernel=SOURCE;
    Check(Rejects([&]{Journal::Initial(p,peer,Operations,Root);}),"target kernel cannot equal source");
    Publisher db;Journal group(p,Peer,Operations,Root,db.Callback());
    Check(db.Writes.size()==1&&db.Durable==initial,"durable group plan before any mirror");
    auto record=[&](std::size_t index,std::string phase,std::uint64_t revision)
    {group.Record(index?LUN2:LUN1,Observe(initial,index,std::move(phase),revision));};
    auto admission=Observe(initial,0,"AdmissionIntent",1);
    auto spoof=admission;spoof["SourceFileIdentity"]="different";
    Check(Rejects([&]{group.Record(LUN1,spoof);}),"wrong backing identity cannot obtain willingness");
    spoof=admission;spoof["SourceRuntimeId"]=SOURCE;
    Check(Rejects([&]{group.Record(LUN1,spoof);}),"another runtime cannot publish progress");
    spoof=admission;spoof["TargetRoot"]="elsewhere";
    Check(Rejects([&]{group.Record(LUN1,spoof);}),"scratch-root substitution refused");
    spoof=admission;spoof["OperationId"]=OP2;
    Check(Rejects([&]{group.Record(LUN1,spoof);}),"different exact operation refused");
    Check(Rejects([&]{group.Record(LUN2,admission);}),"cannot move receipt to another LUN");
    Check(Rejects([&]{record(0,"Admitted",1);}),"can't skip durable intent");
    record(0,"AdmissionIntent",1);record(1,"AdmissionIntent",1);record(0,"Admitted",2);record(1,"Admitted",2);
    Check(db.Durable.at("Revision")==5,"independent child revisions aggregated exactly");
    Check(Rejects([&]{record(0,"StartIntent",2);}),"stale child revision");
    Check(Rejects([&]{record(0,"StartIntent",4);}),"skipped child revision");
    record(0,"StartIntent",3);record(0,"Mirroring",4);record(0,"Synchronized",5);
    record(1,"StartIntent",3);record(1,"Mirroring",4);record(1,"Synchronized",5);
    Check(db.Durable.at("StorageConsistencyVerified")==false&&db.Durable.at("ForwardMigrationEligible")==false,
        "all disks synchronized still cannot establish VM-wide consistency or grant a writer");
    auto receipt=Journal::Recovery(db.Durable,p,Peer,Operations,Root);
    Check(receipt.at("ReplayAllowed")==false&&receipt.at("Members").at(1).at("RecordedLastPhase")=="Synchronized","restart can read, never replay");
    auto corrupt=db.Durable;corrupt["Members"].erase(corrupt["Members"].begin());
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"missing durable disk rejected");
    corrupt=db.Durable;std::swap(corrupt["Members"][0],corrupt["Members"][1]);
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"slot order cannot be swapped");
    corrupt=db.Durable;corrupt["Vmgs"]="Captured";
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"unverified VMGS receipt rejected");
    corrupt=db.Durable;corrupt["RuntimeState"]="Captured";
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"unverified runtime state receipt rejected");
    corrupt=db.Durable;corrupt["Revision"]=448;
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"wrong group revision rejected");
    corrupt=db.Durable;corrupt["Members"][0]["Mirror"]["Phase"]="Breaking";
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"Break outside group contract");
    corrupt=db.Durable;corrupt["Members"][0]["Mirror"]["DiskEvidence"]["TargetPath"]="C:/substitute.vhdx";
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"unrelated mirror path rejected");
    corrupt=db.Durable;corrupt["Members"][0]["Mirror"]["DiskEvidence"]["SourceDiskIdentifier"]=SOURCE;
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"wrong native VHD identifier rejected");
    corrupt=db.Durable;corrupt["Members"][0]["Mirror"]["DiskEvidence"]["VirtualSize"]=4096;
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"wrong original capacity rejected");
    corrupt=db.Durable;corrupt["Members"][0]["Mirror"]["Completion"]=1;
    Check(Rejects([&]{Journal::Recovery(corrupt,p,Peer,Operations,Root);}),"impossible native progress");
    wrong=p;wrong.ConfigurationDigest=std::string(64,'a');
    Check(Rejects([&]{Journal::Recovery(db.Durable,wrong,Peer,Operations,Root);}),"changed persistent config bytes");
    wrong=p;wrong.Vmgs.Created++;
    Check(Rejects([&]{Journal::Recovery(db.Durable,wrong,Peer,Operations,Root);}),"VMGS recreation fenced");
    wrong=p;wrong.Disks.at(LUN2).Chain.front().Identity="new backing";
    Check(Rejects([&]{Journal::Recovery(db.Durable,wrong,Peer,Operations,Root);}),"different disk backing fenced");
    peer=Peer;peer.NativeSession++;
    Check(Rejects([&]{Journal::Recovery(db.Durable,p,peer,Operations,Root);}),"different authenticated native session fenced");
    Check(Rejects([&]{record(0,"BreakIntent",6);}),"live attempted Break rejected");
    record(0,"CancelIntent",6);record(0,"Cancelling",7);record(0,"Cancelled",8);
    Check(db.Durable.at("Members").at(0).at("Mirror").at("Phase")=="Cancelled","explicit cancellation records retained observation");
    db.FailAfter=true;
    Check(Rejects([&]{record(1,"CancelIntent",6);})&&group.IsUncertain(),"lost durable reply seals group");
    Check(group.Snapshot().at("Members").at(1).at("Mirror").at("Phase")=="Synchronized"&&
        db.Durable.at("Members").at(1).at("Mirror").at("Phase")=="CancelIntent","do not fabricate a completed write from a lost reply");
    Check(Rejects([&]{record(1,"CancelIntent",6);}),"never replay after ambiguity");
    Check(Journal::Recovery(db.Durable,p,Peer,Operations,Root).at("Members").at(1).at("RecordedLastPhase")=="CancelIntent","owner-loss retains ambiguous intent");
    Publisher second;second.FailBefore=true;
    Check(Rejects([&]{Journal doomed(p,Peer,Operations,Root,second.Callback());})&&second.Durable.is_null(),"initial CAS/publish failure leaves no eligible session");
    db.FailAfter=false;
    Check(Rejects([&]{Journal reopened(p,Peer,Operations,Root,db.Callback());}),"existing group is never adopted");
    std::cout<<checks<<" checks, "<<failed<<" failures\n";return failed?1:0;
}
