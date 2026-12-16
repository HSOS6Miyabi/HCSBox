// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace NanaBox::HcsMigration::StorageGroup
{
using Json=nlohmann::json;
inline constexpr std::size_t MaximumPathBytes=8192,MaximumBackingFiles=128;
inline void Require(bool v)
{if(!v)throw std::invalid_argument("Migration storage plan or receipt does not match the exact expected set.");}
inline bool Guid(std::string const& s)
{
    if(s.size()!=36||s=="00000000-0000-0000-0000-000000000000")return false;
    for(std::size_t i=0;i<s.size();++i)
    {
        auto c=s[i];if(i==8||i==13||i==18||i==23){if(c!='-')return false;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    }
    return true;
}
inline std::string CanonicalGuid(std::string s)
{
    if(s.size()==38&&s.front()=='{'&&s.back()=='}')s=s.substr(1,36);
    for(auto& c:s)if(c>='A'&&c<='F')c=static_cast<char>(c-'A'+'a');
    Require(Guid(s));return s;
}
inline bool Digest(std::string const& s)
{return s.size()==64&&s.find_first_not_of("0123456789abcdef")==s.npos;}
inline std::uint64_t Unsigned(Json const& j)
{
    Require(j.is_number_integer()&&(j.is_number_unsigned()||j.get<std::int64_t>()>=0));
    return j.get<std::uint64_t>();
}
struct Owner
{
    std::string Runtime,Namespace,Kernel;
    Json Describe()const
    {
        Require(Guid(Runtime)&&Guid(Namespace)&&Guid(Kernel));
        return {{"SourceRuntimeId",Runtime},{"SourceNamespaceId",Namespace},{"SourceKernelId",Kernel}};
    }
};
struct File
{
    std::string Path,Identity;
    std::uint64_t Created=0;
    Json Describe()const
    {
        Require(!Path.empty()&&Path.size()<=MaximumPathBytes&&Path.find('\0')==Path.npos&&
            !Identity.empty()&&Identity.size()<=256&&Created);
        return {{"Path",Path},{"Identity",Identity},{"Created",Created}};
    }
};
struct Disk
{
    std::string Controller;
    std::uint32_t Lun=0;
    std::vector<File> Chain;
    std::uint64_t VirtualBytes=0;
    std::string DiskIdentifier;
    std::string Format;
    Json Describe()const
    {
        Require(!Controller.empty()&&Controller.size()<=256&&Lun<64&&!Chain.empty()&&Chain.size()<=32&&
            VirtualBytes&&Guid(DiskIdentifier)&&(Format=="VHD"||Format=="VHDX"));
        Json chain=Json::array();std::set<std::string> files;
        for(auto const& f:Chain){Require(files.emplace(f.Identity).second);chain.push_back(f.Describe());}
        return {{"ControllerId",Controller},{"Lun",Lun},{"Chain",std::move(chain)},
            {"VirtualBytes",VirtualBytes},{"DiskIdentifier",DiskIdentifier},{"Format",Format}};
    }
};
struct Plan
{
    Owner Source;
    File Configuration,Vmgs,RuntimeState;
    std::string ConfigurationDigest;
    // Ordered by the actual native SCSI controller identifier and LUN.
    std::map<std::pair<std::string,std::uint32_t>,Disk> Disks;
    using Slot=decltype(Disks)::key_type;
    Json Describe()const
    {
        Require(!Disks.empty()&&Disks.size()<=32&&Digest(ConfigurationDigest));
        std::set<std::string> leaves;
        std::map<std::string,std::string> ancestorParents;
        for(auto const* f:{&Configuration,&Vmgs,&RuntimeState})Require(leaves.emplace(f->Identity).second);
        Json disks=Json::array();std::size_t files=0;
        for(auto const& [slot,d]:Disks)
        {
            auto entry=d.Describe();files+=d.Chain.size();Require(files<=MaximumBackingFiles);
            Require(slot==Slot{d.Controller,d.Lun}&&leaves.emplace(d.Chain.front().Identity).second);
            for(std::size_t i=1;i<d.Chain.size();++i)
            {
                auto const parent=i+1<d.Chain.size()?d.Chain[i+1].Identity:std::string{};
                auto const edge=ancestorParents.emplace(d.Chain[i].Identity,parent);
                // One backing file has one next parent (or is a base). Its
                // absolute depth in a chain is not part of that identity.
                Require(edge.first->second==parent);
            }
            disks.push_back(std::move(entry));
        }
        // A read-only shared ancestor is inventoryable. A writable leaf that
        // aliases any VM state or another disk's ancestor is not admitted.
        for(auto const& edge:ancestorParents)Require(!leaves.count(edge.first));
        return {{"Source",Source.Describe()},{"Configuration",Configuration.Describe()},
            {"ConfigurationSha256",ConfigurationDigest},{"Vmgs",Vmgs.Describe()},
            {"RuntimeState",RuntimeState.Describe()},{"Disks",std::move(disks)}};
    }
    Json Diagnostic()const
    {
        (void)Describe();Json disks=Json::array();
        for(auto const& [slot,d]:Disks)disks.push_back({{"ControllerId",slot.first},{"Lun",slot.second},
            {"BackingCount",d.Chain.size()},{"VirtualBytes",d.VirtualBytes}});
        return {{"Version",1},{"Status","ObservedConfiguredStorage"},{"Disks",std::move(disks)},
            {"VmgsPresent",true},{"RuntimeStatePresent",true},{"StateCutCaptured",false},
            {"StorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
    }
};
struct Destination
{
    std::string Session,Target,Namespace,Kernel;
    std::uint32_t NativeSession=0;
    Json Describe(Owner const& source)const
    {
        Require(Guid(Session)&&Guid(Target)&&Guid(Namespace)&&Guid(Kernel)&&source.Kernel!=Kernel&&NativeSession);
        return {{"SessionId",Session},{"TargetId",Target},{"TargetNamespaceId",Namespace},
            {"TargetKernelId",Kernel},{"NativeSessionId",NativeSession}};
    }
};
inline std::string Phase(Json const& disk)
{return disk.is_null()?"New":disk.at("Phase").get<std::string>();}
inline bool KnownPhase(std::string const& phase)
{
    return phase=="AdmissionIntent"||phase=="Admitted"||phase=="AdmissionFailed"||
        phase=="StartIntent"||phase=="Mirroring"||phase=="Synchronized"||phase=="StartFailed"||
        phase=="CancelIntent"||phase=="Cancelling"||phase=="Cancelled"||phase=="Failed"||
        phase=="Uncertain"||phase=="UncertainOutcome";
}
inline bool Next(std::string const& before,std::string const& after)
{
    if(before=="New")return after=="AdmissionIntent";
    if(before=="AdmissionIntent")return after=="Admitted"||after=="AdmissionFailed";
    if(before=="Admitted")return after=="StartIntent";
    if(before=="StartIntent")return after=="Mirroring"||after=="StartFailed"||after=="Uncertain";
    if(before=="Mirroring"||before=="Synchronized")
        return after=="Synchronized"||after=="Mirroring"||after=="CancelIntent"||after=="Failed";
    if(before=="CancelIntent")return after=="Cancelling"||after=="Uncertain";
    if(before=="Cancelling"||before=="Uncertain")
        return after=="Cancelled"||after=="Failed"||after=="UncertainOutcome";
    return false;
}
class Journal
{
public:
    using Publisher=std::function<void(Json const&,Json const&)>;
private:
    Plan Expected;
    Destination Target;
    Json Current;
    Publisher Publish;
    bool Uncertain=false;
    // Publisher performs an atomic compare-and-swap of the old snapshot (or
    // absent null) and verifies protected readback before acknowledging it.
    void Save(Json next)
    {
        Require(!Uncertain);
        try{Publish(Current,next);}catch(...){Uncertain=true;throw;}
        Current=std::move(next);
    }
    static void CheckDisk(Json const& disk,Json const& member,Plan const& plan,Destination const& target)
    {
        Require(disk.is_object()&&disk.size()==18&&disk.at("Version")==1&&disk.at("SessionId")==target.Session&&
            disk.at("SourceRuntimeId")==plan.Source.Runtime&&disk.at("OperationId")==member.at("OperationId")&&
            disk.at("SourcePath")==member.at("SourcePath")&&disk.at("SourceFileIdentity")==member.at("SourceFileIdentity")&&
            disk.at("TargetRoot")==member.at("TargetRoot")&&disk.at("JournalUncertain")==false&&
            disk.at("VmStorageConsistencyVerified")==false&&disk.at("ForwardMigrationEligible")==false&&
            disk.at("NativeInFlight").is_boolean()&&KnownPhase(Phase(disk))&&Unsigned(disk.at("Revision"))>0);
        Require(Unsigned(disk.at("NativeStatus"))<=(std::numeric_limits<std::uint32_t>::max)());
        auto current=Unsigned(disk.at("Current")),total=Unsigned(disk.at("Completion"));
        Require(current<=total);
        auto const& phase=Phase(disk);auto const outcome=disk.at("Outcome").get<std::string>();
        Require(outcome.empty()||outcome=="Cancel");
        if(phase=="Synchronized")Require(total&&current==total&&disk.at("NativeInFlight")==true);
        if(phase=="Cancelled")Require(outcome=="Cancel"&&disk.at("NativeInFlight")==false);
        auto const& evidence=disk.at("DiskEvidence");
        if(phase=="AdmissionIntent"||phase=="AdmissionFailed")Require(evidence.is_null());
        else
        {
            auto key=Plan::Slot{member.at("ControllerId").get<std::string>(),
                member.at("Lun").get<std::uint32_t>()};
            auto const& expected=plan.Disks.at(key);auto root=member.at("TargetRoot").get<std::string>();
            auto targetPath=evidence.at("TargetPath").get<std::string>();
            std::replace(root.begin(),root.end(),'/','\\');std::replace(targetPath.begin(),targetPath.end(),'/','\\');
            if(root.back()!='\\')root+='\\';
            root+=member.at("OperationId").get<std::string>()+"\\mirror."+(expected.Format=="VHD"?"vhd":"vhdx");
            Require(evidence.is_object()&&evidence.size()==6&&evidence.at("SourceFileIdentity")==member.at("SourceFileIdentity")&&
                CanonicalGuid(evidence.at("SourceDiskIdentifier").get<std::string>())==expected.DiskIdentifier&&
                Unsigned(evidence.at("VirtualSize"))==expected.VirtualBytes&&targetPath==root&&
                evidence.at("IdentityScope")=="LocalSourceFileOnly"&&evidence.at("VmStorageConsistencyVerified")==false);
        }
    }
public:
    using Operations=std::map<Plan::Slot,std::string>;
    static Json Initial(Plan const& plan,Destination const& target,Operations const& operations,std::string const& targetRoot)
    {
        auto expected=plan.Describe(),destination=target.Describe(plan.Source);
        Require(operations.size()==plan.Disks.size()&&!targetRoot.empty()&&targetRoot.size()<=MaximumPathBytes&&
            targetRoot.find('\0')==targetRoot.npos);
        std::set<std::string> ids;Json members=Json::array();
        for(auto const& [slot,d]:plan.Disks)
        {
            auto op=operations.at(slot);Require(Guid(op)&&ids.emplace(op).second);
            members.push_back({{"ControllerId",slot.first},{"Lun",slot.second},{"OperationId",std::move(op)},
                {"SourcePath",d.Chain.front().Path},{"SourceFileIdentity",d.Chain.front().Identity},
                {"TargetRoot",targetRoot},{"Mirror",nullptr}});
        }
        return {{"Version",1},{"Revision",1},{"Plan",std::move(expected)},{"Destination",std::move(destination)},
            {"Members",std::move(members)},{"Vmgs","NotCaptured"},{"RuntimeState","NotCaptured"},
            {"StorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
    }
    // Reconciliation validates previously flushed evidence, never reopens or
    // replays an operation. Exact plan, enrollment, disk order and operation
    // identifiers are trusted input, not reconstructed from the receipt.
    static Json Recovery(Json const& persisted,Plan const& expected,Destination const& target,
        Operations const& operationIds,std::string const& targetRoot)
    {
        auto exact=Initial(expected,target,operationIds,targetRoot);
        Require(persisted.is_object()&&persisted.size()==exact.size()&&persisted.at("Members").is_array()&&
            persisted.at("Members").size()==exact.at("Members").size());
        auto revision=Unsigned(persisted.at("Revision"));std::uint64_t memberRevisions=0;Json observations=Json::array();
        for(std::size_t i=0;i<exact.at("Members").size();++i)
        {
            auto& member=exact["Members"][i];
            auto const& durable=persisted.at("Members").at(i).at("Mirror");
            if(!durable.is_null())
            {
                CheckDisk(durable,member,expected,target);
                auto n=Unsigned(durable.at("Revision"));
                Require(n<=(std::numeric_limits<std::uint64_t>::max)()-memberRevisions-1);memberRevisions+=n;
            }
            observations.push_back({{"ControllerId",member.at("ControllerId")},{"Lun",member.at("Lun")},
                {"RecordedLastPhase",Phase(durable)}});
            member["Mirror"]=durable;
        }
        exact["Revision"]=revision;Require(revision==memberRevisions+1&&exact==persisted);
        return {{"Version",1},{"Status","OwnerLostReconciliationRequired"},{"LastDurableRevision",revision},
            {"Members",std::move(observations)},{"ReplayAllowed",false},{"StorageConsistencyVerified",false},
            {"ForwardMigrationEligible",false}};
    }
    Journal(Plan plan,Destination target,Operations const& operations,std::string const& targetRoot,Publisher publisher):
        Expected(std::move(plan)),Target(std::move(target)),Publish(std::move(publisher))
    {
        Require(static_cast<bool>(Publish));Save(Initial(Expected,Target,operations,targetRoot));
    }
    Journal(Journal const&)=delete;Journal& operator=(Journal const&)=delete;
    void PreserveUncertain()noexcept{Uncertain=true;}
    bool IsUncertain()const noexcept{return Uncertain;}
    Json const& Snapshot()const noexcept{return Current;}
    void Record(Plan::Slot const& slot,Json const& mirror)
    {
        Require(!Uncertain);auto next=Current;
        for(auto& member:next["Members"])
        {
            if(member.at("ControllerId")!=slot.first||member.at("Lun")!=slot.second)continue;
            CheckDisk(mirror,member,Expected,Target);
            auto& disk=member["Mirror"];auto old=disk.is_null()?0:Unsigned(disk.at("Revision"));
            auto revision=Unsigned(next.at("Revision"));
            Require(revision<(std::numeric_limits<std::uint64_t>::max)()&&Unsigned(mirror.at("Revision"))==old+1&&
                Next(Phase(disk),Phase(mirror)));
            disk=mirror;next["Revision"]=revision+1;Save(std::move(next));return;
        }
        Require(false);
    }
};
}
