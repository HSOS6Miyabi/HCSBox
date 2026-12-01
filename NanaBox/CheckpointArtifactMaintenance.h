// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactStore.h"
#include "CheckpointArtifactIdentity.h"
#include "NanaBox.Configuration.Specification.h"
#include <memory>
#include <set>
#include <filesystem>

namespace NanaBox::CheckpointMaintenance
{
using Json=nlohmann::json;
inline bool Active(Json const& record){return record.at("Phase")!="ReleasedUnsubmitted";}
// Schema 3 is deliberate: older writers must reject reservations rather than
// silently ignoring an optional field on a schema they already understand.
inline void Validate(Json const& ledger)
{
    auto schema=ledger.at("ArtifactLedgerSchema").get<std::uint64_t>();
    if(schema<3)
    {
        if(ledger.contains("MaintenanceReservations"))throw winrt::hresult_access_denied();
        return;
    }
    if(schema!=3||!ledger.contains("MaintenanceReservations")||!ledger.at("MaintenanceReservations").is_array()||
        ledger.at("MaintenanceReservations").size()>4096)throw winrt::hresult_access_denied();
    std::set<std::string> ids,operations;
    auto number=[](Json const& value)
    {if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0))throw winrt::hresult_access_denied();return value.get<std::uint64_t>();};
    auto id=[](Json const& value)
    {auto text=value.get<std::string>();if(CanonicalNativeCheckpointId(text)!=text)throw winrt::hresult_access_denied();return text;};
    auto text=[](Json const& value)
    {auto result=value.get<std::string>();if(result.empty()||result.size()>32767||result.find('\0')!=result.npos)throw winrt::hresult_access_denied();return result;};
    auto local=[&](Json const& value)
    {
        auto path=std::wstring(winrt::to_hstring(text(value)).c_str());
        if(path.size()<4||path[1]!=L':'||path[2]!=L'\\'||path.find(L':',2)!=path.npos||path.find(L'/')!=path.npos||
            !((path[0]>=L'A'&&path[0]<=L'Z')||(path[0]>=L'a'&&path[0]<=L'z')))throw winrt::hresult_access_denied();
        for(auto const& part:std::filesystem::path(path))if(part==L"."||part==L"..")throw winrt::hresult_access_denied();return path;
    };
    for(auto const& row:ledger.at("MaintenanceReservations"))
    {
        if(!row.is_object()||row.size()!=14||number(row.at("Version"))!=1||row.at("Kind")!="OfflineVhdMirror"||
            !ids.emplace(id(row.at("Id"))).second||!operations.emplace(id(row.at("OperationId"))).second)
            throw winrt::hresult_access_denied();
        (void)id(row.at("ManagedDiskId"));(void)number(row.at("InitialLedgerRevision"));(void)number(row.at("Revision"));
        auto const& owner=row.at("Owner");
        if(!owner.is_object()||owner.size()!=3||!number(owner.at("ProcessId"))||number(owner.at("ProcessId"))>MAXDWORD||
            !number(owner.at("ProcessCreationTime")))throw winrt::hresult_access_denied();
        (void)id(owner.at("Incarnation"));
        auto const& source=row.at("Source");
        if(!source.is_object()||source.size()!=4)throw winrt::hresult_access_denied();
        ValidateCheckpointArtifactIdentity(source.at("BackingIdentity").get<std::string>());
        auto sourcePath=local(source.at("Path"));
        auto sourceVolume=CheckpointArtifacts::ValidateVolumePath(text(source.at("VolumePath")));(void)id(source.at("DiskIdentifier"));
        auto const& target=row.at("TargetDirectory");
        if(!target.is_object()||target.size()!=2)throw winrt::hresult_access_denied();
        auto targetPath=local(target.at("Path"));
        auto targetVolume=CheckpointArtifacts::ValidateVolumePath(text(target.at("VolumePath")));
        auto sourceFile=std::filesystem::path(sourcePath),physicalFile=std::filesystem::path(sourceVolume);
        auto expectedTarget=sourceFile.parent_path().parent_path()/(L"mirror-"+std::wstring(winrt::to_hstring(row.at("OperationId").get<std::string>())));
        auto expectedVolume=physicalFile.parent_path().parent_path()/expectedTarget.filename();
        if(::_wcsicmp(sourceFile.filename().c_str(),L"scratch.vhdx")||
            ::_wcsicmp(sourceFile.parent_path().filename().c_str(),winrt::to_hstring(row.at("ManagedDiskId").get<std::string>()).c_str())||
            ::_wcsicmp(expectedTarget.c_str(),targetPath.c_str())||::_wcsicmp(expectedVolume.c_str(),targetVolume.c_str()))throw winrt::hresult_access_denied();
        auto const& witness=row.at("DirectoryWitness");
        if(!witness.is_object()||witness.size()!=3||number(witness.at("Version"))!=1||witness.at("LayerId")!=row.at("ManagedDiskId"))
            throw winrt::hresult_access_denied();
        ValidateCheckpointArtifactIdentity(witness.at("DirectoryIdentity").get<std::string>());
        auto phase=row.at("Phase").get<std::string>();auto intent=row.at("NativeIntent").get<std::string>();
        if(phase!="Reserved"&&phase!="StartIntent"&&phase!="CancelIntent"&&phase!="BreakIntent"&&phase!="OwnerLost"&&phase!="ReleasedUnsubmitted")
            throw winrt::hresult_access_denied();
        if(intent!="None"&&intent!="Start"&&intent!="Cancel"&&intent!="Break")throw winrt::hresult_access_denied();
        if(((phase=="Reserved"||phase=="ReleasedUnsubmitted")&&intent!="None")||
            (phase=="StartIntent"&&intent!="Start")||(phase=="CancelIntent"&&intent!="Cancel")||(phase=="BreakIntent"&&intent!="Break")||
            !row.at("NativeOutcome").is_null())throw winrt::hresult_access_denied();
    }
}
inline bool HasActive(Json const& ledger)
{
    Validate(ledger);if(!ledger.contains("MaintenanceReservations"))return false;
    for(auto const& row:ledger.at("MaintenanceReservations"))if(Active(row))return true;return false;
}
inline void ValidateTransition(Json const& before,Json const& after)
{
    Validate(before);Validate(after);
    auto const oldRows=before.value("MaintenanceReservations",Json::array());
    auto const newRows=after.value("MaintenanceReservations",Json::array());
    if(before.at("ArtifactLedgerSchema")==3&&after.at("ArtifactLedgerSchema")!=3)throw winrt::hresult_access_denied();
    for(auto const& oldRow:oldRows)
    {
        Json const* found=nullptr;for(auto const& row:newRows)if(row.at("Id")==oldRow.at("Id"))found=&row;
        if(!found)throw winrt::hresult_access_denied(L"Maintenance evidence cannot be removed.");
        if(*found==oldRow)continue;
        auto oldFixed=oldRow,newFixed=*found;
        for(auto field:{"Revision","Phase","NativeIntent"}){oldFixed.erase(field);newFixed.erase(field);}
        if(oldFixed!=newFixed)throw winrt::hresult_access_denied(L"Maintenance identities and owners are immutable.");
        auto revision=oldRow.at("Revision").get<std::uint64_t>();
        if(revision==UINT64_MAX||found->at("Revision").get<std::uint64_t>()!=revision+1)throw winrt::hresult_access_denied();
        auto oldPhase=oldRow.at("Phase").get<std::string>(),newPhase=found->at("Phase").get<std::string>();
        bool allowed=(oldPhase=="Reserved"&&(newPhase=="StartIntent"||newPhase=="ReleasedUnsubmitted"||newPhase=="OwnerLost"))||
            (oldPhase=="StartIntent"&&(newPhase=="CancelIntent"||newPhase=="BreakIntent"||newPhase=="OwnerLost"))||
            ((oldPhase=="CancelIntent"||oldPhase=="BreakIntent")&&newPhase=="OwnerLost");
        if(!allowed||(newPhase=="OwnerLost"&&found->at("NativeIntent")!=oldRow.at("NativeIntent")))throw winrt::hresult_access_denied();
    }
    for(auto const& row:newRows)
    {
        bool existing=false;for(auto const& oldRow:oldRows)if(oldRow.at("Id")==row.at("Id"))existing=true;
        if(!existing&&(row.at("Phase")!="Reserved"||row.at("NativeIntent")!="None"||row.at("Revision")!=0||
            row.at("InitialLedgerRevision")!=before.at("Revision")))throw winrt::hresult_access_denied();
    }
}
inline std::set<std::string> ReservedIdentities(Json const& ledger)
{
    Validate(ledger);std::set<std::string> result;
    if(ledger.contains("MaintenanceReservations"))for(auto const& row:ledger.at("MaintenanceReservations"))
        if(Active(row))result.emplace(row.at("Source").at("BackingIdentity").get<std::string>());
    return result;
}
inline void RequireIdentitiesAllowed(Json const& ledger,std::set<std::string> const& identities)
{
    for(auto const& id:ReservedIdentities(ledger))if(identities.count(id))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"An unresolved storage maintenance reservation retains this backing file.");
}
// IO helpers acquire only the short global policy guard. Layer callers must
// also retain their existing Store lock from check through durable/native work.
// Publication callers retain their existing global guard through the write.
void RequireDiskAllowed(std::wstring const& path);
void RequireFileAllowed(std::wstring const& path);
void RequireDirectoryAllowed(std::wstring const& path);
void RequireConfigurationAllowed(VirtualMachineConfiguration const& configuration,std::wstring const& workingDirectory);

struct ReserveRequest
{
    std::string ManagedDiskId,OperationId;
    std::uint64_t ExpectedLedgerRevision=0,ExpectedDisksRevision=0;
    bool Confirmed=false;
};
enum class NativeIntent { Start,Cancel,Break };
// Internal exact-owner reservation. There is no reopen/resume constructor,
// arbitrary release, native-result boolean, CLI parser or migration admission.
class Reservation
{
    struct State;std::unique_ptr<State> Value;
    explicit Reservation(std::unique_ptr<State> value);
public:
    static Json Capabilities();
    static Json InspectReservations();
    static std::unique_ptr<Reservation> ReserveManagedScratchMirror(ReserveRequest const& request);
    ~Reservation();
    Reservation(Reservation const&)=delete;Reservation& operator=(Reservation const&)=delete;
    Json Inspect();
    Json PublishNativeIntent(NativeIntent intent,std::uint64_t expectedReservationRevision);
    Json ReleaseUnsubmitted(std::uint64_t expectedReservationRevision);
};
} // namespace NanaBox::CheckpointMaintenance
