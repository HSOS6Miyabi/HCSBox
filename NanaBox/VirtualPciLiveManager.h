// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciLiveWire.h"
#include "WcowParentMutationGuard.h"
#include "VirtualPciNative.h"
#include "HcsLayerStore.h"
#include "HcsNamespaceApi.h"
#include "HcsLayerVmStorageScope.h"
#include <thread>
#include <new>

namespace NanaBox::VirtualPciLive
{
    struct NativeOperation
    {
        virtual ~NativeOperation()=default;
        virtual HRESULT Submit()=0;
        virtual void Wait(DWORD budget)=0;
        virtual HRESULT Result()=0;
        virtual Json Describe(){return Json::object();}
    };
    struct Backend
    {
        virtual ~Backend()=default;
        virtual void VerifyOwner()=0;
        virtual std::unique_ptr<NativeOperation> Prepare(Json const& request)=0;
        virtual void Admit(VirtualPciConfiguration const& addition,std::uint32_t minor)=0;
    };
    class NativeBackend final:public Backend
    {
        struct Lease
        {
            HCS_SYSTEM System=nullptr;
            ~Lease(){if(System)::HcsCloseComputeSystem(System);}
        };
        std::shared_ptr<Lease> Owner=std::make_shared<Lease>();
        std::string Name,Runtime,State;
        class Modify final:public NativeOperation
        {
            std::shared_ptr<Lease> Owner;std::wstring Request;HcsLayers::VmStorageScope StorageScope;HcsWorkflows::Operation Operation;
            std::unique_ptr<WcowParentPublication::GenericMutation> ParentMutation;
        public:
            Modify(std::shared_ptr<Lease> owner,Json const& request):Owner(std::move(owner)),Request(winrt::to_hstring(request.dump()))
            {StorageScope.Document(request,HcsLayers::VmStorageScope::WorkingDirectory());}
            HRESULT Submit()override
            {ParentMutation=std::make_unique<WcowParentPublication::GenericMutation>(Owner->System);auto result=::HcsModifyComputeSystem(Owner->System,Operation.get(),Request.c_str(),nullptr);if(SUCCEEDED(result))Operation.MarkSubmitted();return result;}
            void Wait(DWORD budget)override{HcsWorkflows::Document document;(void)Operation.Wait(budget,document);}
            HRESULT Result()override{HcsWorkflows::Document document;return Operation.Result(document);}
            Json Describe()override{return Operation.Inspect();}
        };
    public:
        NativeBackend(std::string const& name,std::string const& runtime,std::string const& namespaceId):Name(name),Runtime(runtime)
        {winrt::check_hresult(HcsNamespaceApi::Instance().Open(namespaceId,name,&Owner->System));VerifyOwner();}
        void VerifyOwner()override
        {
            HcsWorkflows::Operation operation;winrt::check_hresult(::HcsGetComputeSystemProperties(Owner->System,operation.get(),L"{}"));operation.MarkSubmitted();
            HcsWorkflows::Document document;winrt::check_hresult(operation.Wait(5000,document));auto properties=document.Parse();
            if(properties.value("SystemType",std::string())!="VirtualMachine"||
                CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(Runtime)||
                (properties.contains("Id")&&properties.at("Id")!=Name))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The owned Virtual PCI runtime changed.");
            State=properties.value("State",std::string());
        }
        std::unique_ptr<NativeOperation> Prepare(Json const& request)override
        {
            if(State!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"Resume the exact live VM before changing Virtual PCI devices.");
            return std::make_unique<Modify>(Owner,request);
        }
        void Admit(VirtualPciConfiguration const& addition,std::uint32_t minor)override
        {VirtualPciPreparedDevices prepared(addition,minor);prepared.Verify(addition);}
    };
    struct Journal
    {
        virtual ~Journal()=default;
        virtual Json Read(std::string const& scope,std::string const& runtime)=0;
        virtual void Write(std::string const& scope,std::string const& runtime,Json const& record)=0;
    };
    class ProtectedJournal final:public Journal
    {
        static constexpr wchar_t File[]=L"virtualpci-live.json";
        static Json ReadAll(HcsLayers::Store& store)
        {
            auto path=store.RootPath()/File;auto attributes=::GetFileAttributesW(path.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES)
            {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return {{"Version",1},{"Entries",Json::object()}};winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
            auto result=Json::parse(RuntimeStorage::ReadProtectedText(path,16*1024*1024));
            if(!result.is_object()||result.size()!=2||Unsigned(result.at("Version"))!=1||!result.at("Entries").is_object()||result.at("Entries").size()>4096)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Invalid Virtual PCI operation journal.");
            return result;
        }
        static std::string Key(std::string const& scope,std::string const& runtime){return scope+"\n"+runtime;}
    public:
        Json Read(std::string const& scope,std::string const& runtime)override
        {
            // Inspect constructs the manager too. Reading must not create a
            // store or lock file; a present but unreadable store still fails.
            HcsLayers::Store store(HcsLayers::Store::OpenMode::Existing);
            if(!store.Exists())return nullptr;
            auto value=ReadAll(store);auto found=value.at("Entries").find(Key(scope,runtime));
            return found==value.at("Entries").end()?Json(nullptr):*found;
        }
        void Write(std::string const& scope,std::string const& runtime,Json const& record)override
        {
            HcsLayers::Store store;auto value=ReadAll(store);auto key=Key(scope,runtime);
            if(!value.at("Entries").contains(key)&&value.at("Entries").size()>=4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DISK_FULL));
            value["Entries"][key]=record;
            if(value.dump().size()>16*1024*1024)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DISK_FULL),L"The protected Virtual PCI journal reached its storage budget.");
            store.WriteMetadata(store.RootPath()/File,value);
            if(ReadAll(store)!=value)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        }
    };
    // All Execute calls run on the existing runtime owner queue. Native callbacks
    // never edit runtime state. Journal Intent+Submitted precede native dispatch.
    class Manager
    {
        std::string Name,Runtime,Scope;std::uint64_t Epoch;std::uint32_t Minor;
        VirtualPciConfiguration Active;Json Record;
        std::unique_ptr<Backend> Native;std::unique_ptr<Journal> Storage;
        std::unique_ptr<NativeOperation> Pending;
        bool Dirty=false,RecoveredWithoutHandle=false,DispatchAttempted=false;
        std::function<void(VirtualPciConfiguration const&)> CommitConfiguration;
        void Publish(){Dirty=true;Storage->Write(Scope,Runtime,Record);Dirty=false;}
        static void Retain(std::unique_ptr<NativeOperation> operation)noexcept
        {
            // Abandoned UI owners cannot close an accepted native operation.
            // This reaper observes only the operation handle, never a runtime.
            auto retained=new(std::nothrow) std::unique_ptr<NativeOperation>(std::move(operation));
            if(!retained){(void)operation.release();return;}
            try {std::thread([retained]()
            {
                for(;;)
                {
                    try {if(!Unknown((*retained)->Result())){delete retained;return;}}catch(...){}
                    ::Sleep(1000);
                }
            }).detach();}catch(...){/* retain until process termination */}
        }
        Json Visible(std::string const& error={},std::string const& selected={})const
        {
            auto phase=Record.at("Phase").get<std::string>();
            auto active=FromVirtualPciConfiguration(Active);bool complete=true;
            if(!selected.empty())
            {
                complete=false;
                active=active.contains(selected)?Json{{selected,active.at(selected)}}:Json::object();
            }
            if(active.dump().size()>48*1024){active=Json::object();complete=false;}
            return {{"Version",1},{"Success",error.empty()},{"RuntimeId",Runtime},{"VmIdentity",Name},{"Epoch",Epoch},
                {"Revision",Record.at("Revision")},{"Phase",phase},{"Frozen",Frozen()},
                {"RequestId",Record.value("RequestId",std::string())},{"ActiveDevices",active},{"ActiveDevicesComplete",complete},
                {"ActiveDeviceCount",Active.Devices.size()},{"SelectedInstance",!selected.empty()},
                {"ActiveDevicesBasis","Owned creation and successful HCS completions; no PCI readback"},
                {"NativeOutcomeUnknown",phase=="Intent"||phase=="Submitted"},
                {"HcsCompleted",phase=="NativeSucceeded"||phase=="Committed"}, {"GuestReadiness","NotVerified"},
                {"NativeHResult",Record.contains("HResult")?Record.at("HResult"):Json(nullptr)},
                {"MetadataCommitted",phase=="Committed"&&!Dirty},{"JournalPublicationPending",Dirty},{"OperationHandleRetained",static_cast<bool>(Pending)},
                {"Recovery",phase=="Submitted"&&!Pending?"Operation handle unavailable: end this exact runtime epoch; do not replay native work":"Settle polls the retained handle and retries metadata only"},
                {"Error",error.size()>4096?"The error exceeded the response budget; inspect the phase and native HRESULT.":error}};
        }
        Json Settle()
        {
            try
            {
                auto phase=Record.at("Phase").get<std::string>();
                if((phase=="Intent"||phase=="Submitted")&&!Pending&&!RecoveredWithoutHandle&&!DispatchAttempted)
                {Record["Phase"]="NativeFailed";Record["HResult"]=static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED));phase="NativeFailed";}
                if(phase=="Submitted")
                {
                    if(!Pending)return Visible("Native outcome is unknown and the operation handle is unavailable. This runtime remains frozen.");
                    Pending->Wait(1000);auto outcome=Pending->Result();
                    if(Unknown(outcome))return Visible();
                    Record["HResult"]=static_cast<std::uint32_t>(outcome);
                    Record["Phase"]=SUCCEEDED(outcome)?"NativeSucceeded":"NativeFailed";
                    if(SUCCEEDED(outcome))Active=ToVirtualPciConfiguration(Record.at("After"));
                }
                phase=Record.at("Phase").get<std::string>();
                if(phase=="NativeSucceeded")
                {
                    // Persist known native success before configuration commit.
                    // A failed commit/reply is settled without another Modify.
                    Publish();Pending.reset();
                    CommitConfiguration(ToVirtualPciConfiguration(Record.at("After")));
                    Record["Phase"]="Committed";Publish();
                }
                else if(phase=="NativeFailed"){Publish();Pending.reset();}
                else if(phase=="Committed"&&Dirty)Publish();
                return Visible();
            }
            catch(winrt::hresult_error const& error){return Visible(winrt::to_string(error.message()));}
            catch(std::exception const& error){return Visible(error.what());}
        }
    public:
        Manager(std::string name,std::string runtime,std::string namespaceId,std::uint64_t epoch,std::uint32_t minor,
            VirtualPciConfiguration active,std::function<void(VirtualPciConfiguration const&)> commit,
            std::unique_ptr<Backend> backend={},std::unique_ptr<Journal> journal={})
            :Name(std::move(name)),Runtime(CanonicalNativeCheckpointId(runtime)),Scope(namespaceId+"\n"+Name),Epoch(epoch),Minor(minor),Active(std::move(active)),
            Native(backend?std::move(backend):std::make_unique<NativeBackend>(Name,Runtime,namespaceId)),
            Storage(journal?std::move(journal):std::make_unique<ProtectedJournal>()),CommitConfiguration(std::move(commit))
        {
            if(!Epoch||!CommitConfiguration)throw std::invalid_argument("Virtual PCI manager requires an owned epoch and metadata commit");
            VirtualPciText(Name,"VM identity");
            if(Name.size()>1024)throw std::invalid_argument("Virtual PCI live VM identity exceeds its control-message budget");
            Native->VerifyOwner();Record=Storage->Read(Scope,Runtime);
            if(Record.is_null())Record={{"Version",1},{"Phase","Idle"},{"Revision",0},{"Epoch",Epoch},{"SeenRequests",Json::array()}};
            auto phase=Record.at("Phase").get<std::string>();
            if(Unsigned(Record.at("Version"))!=1||Unsigned(Record.at("Epoch"))!=Epoch||
                (phase!="Idle"&&phase!="Intent"&&phase!="Submitted"&&phase!="NativeSucceeded"&&phase!="NativeFailed"&&phase!="Committed"))
                throw std::invalid_argument("Invalid owned Virtual PCI journal binding");
            (void)Unsigned(Record.at("Revision"));
            auto const& seen=Record.at("SeenRequests");std::set<std::string> ids;
            if(!seen.is_array()||seen.size()>1024||seen.size()!=Unsigned(Record.at("Revision")))
                throw std::invalid_argument("Invalid Virtual PCI request history");
            for(auto const& item:seen)
            {
                auto id=CanonicalNativeCheckpointId(item.get<std::string>());
                if(id!=item.get<std::string>()||!ids.insert(id).second)throw std::invalid_argument("Noncanonical or repeated Virtual PCI request history ID");
            }
            if(phase!="Idle")
            {
                auto const& request=Record.at("Request");Validate(request);auto revision=Unsigned(Record.at("Revision"));
                if(!revision||Unsigned(request.at("ExpectedRevision"))!=revision-1||
                    CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=Runtime||
                    request.at("VmIdentity")!=Name||Unsigned(request.at("Epoch"))!=Epoch||
                    CanonicalNativeCheckpointId(request.at("RequestId").get<std::string>())!=Record.at("RequestId").get<std::string>())
                    throw std::invalid_argument("Virtual PCI journal request does not match the owned operation");
                if(ids.find(Record.at("RequestId").get<std::string>())==ids.end())throw std::invalid_argument("Current Virtual PCI request is missing from its durable history");
                auto before=ToVirtualPciConfiguration(Record.at("Before"));auto typed=Typed(request);
                (void)PlanVirtualPciLiveRequest(typed,before,Name,Epoch,Minor);
                auto after=before;
                if(typed.Operation==VirtualPciLiveOperation::Add)after.Devices.emplace(typed.InstanceId,*typed.Device);
                else after.Devices.erase(typed.InstanceId);
                if(FromVirtualPciConfiguration(after)!=Record.at("After"))throw std::invalid_argument("Virtual PCI journal target was altered");
                if(phase=="NativeSucceeded"||phase=="NativeFailed"||phase=="Committed")
                {
                    auto status=Unsigned(Record.at("HResult"));
                    if(status>UINT32_MAX||((phase=="NativeFailed")!=FAILED(static_cast<HRESULT>(status))))
                        throw std::invalid_argument("Virtual PCI journal terminal result disagrees with its phase");
                }
            }
            if(phase=="NativeSucceeded"||phase=="Committed")Active=ToVirtualPciConfiguration(Record.at("After"));
            else if(phase!="Idle")Active=ToVirtualPciConfiguration(Record.at("Before"));
            // An Intent recovered without a handle is conservative: the process
            // could have died after Submitted reached durable storage.
            if(phase=="Intent")Record["Phase"]="Submitted";
            RecoveredWithoutHandle=phase=="Intent"||phase=="Submitted";
        }
        ~Manager(){if(Pending&&Record.at("Phase")=="Submitted")Retain(std::move(Pending));}
        bool Frozen()const
        {auto phase=Record.at("Phase").get<std::string>();return Dirty||phase=="Intent"||phase=="Submitted"||phase=="NativeSucceeded";}
        Json Execute(Json const& request)
        {
            Validate(request);Native->VerifyOwner();auto action=request.at("Action").get<std::string>();
            if(action=="Inspect")
            {
                auto selected=request.value("InstanceId",std::string());
                auto result=Visible({},selected);
                if(!selected.empty())
                {
                    auto phase=Record.at("Phase").get<std::string>();
                    auto const journalInstance=(phase=="Intent"||phase=="Submitted"||phase=="NativeSucceeded"||phase=="Committed")?
                        Record.at("Request").at("InstanceId").get<std::string>():std::string();
                    auto evidence=DescribeVirtualPciSelection(selected,Active,
                        phase=="Intent"||phase=="Submitted"?journalInstance:std::string(),false);
                    if(auto publication=VirtualPciSelectedPublication(selected,journalInstance,phase,Dirty))
                        evidence["PublicationState"]=publication;
                    result["SelectedDeviceEvidence"]=std::move(evidence);
                }
                return result;
            }
            if(action=="ForcePowerOff")throw std::invalid_argument("Force termination belongs to the owned runtime, not the PCI submission manager");
            if(CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=Runtime||
                request.at("VmIdentity")!=Name||Unsigned(request.at("Epoch"))!=Epoch)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto id=CanonicalNativeCheckpointId(request.at("RequestId").get<std::string>());
            if(action=="Settle")
            {if(Record.value("RequestId",std::string())!=id)throw std::invalid_argument("No matching owned Virtual PCI operation");return Settle();}
            if(Record.value("RequestId",std::string())==id)
            {if(Record.at("Request")!=request)throw std::invalid_argument("Virtual PCI request ID was reused with another payload");return Settle();}
            for(auto const& seen:Record.at("SeenRequests"))if(seen==id)throw std::invalid_argument("This Virtual PCI request ID already belongs to an earlier settled operation");
            if(Frozen())return Visible("Finish or recover the pending Virtual PCI operation before another mutation.");
            if(Unsigned(request.at("ExpectedRevision"))!=Unsigned(Record.at("Revision")))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto typed=Typed(request);auto document=PlanVirtualPciLiveRequest(typed,Active,Name,Epoch,Minor);
            auto after=Active;after.Configured=true;
            if(action=="Add")
            {
                VirtualPciConfiguration addition;addition.Configured=true;addition.Devices.emplace(typed.InstanceId,*typed.Device);
                Native->Admit(addition,Minor);after.Devices.emplace(typed.InstanceId,*typed.Device);
            }
            else after.Devices.erase(typed.InstanceId);
            Native->VerifyOwner();auto operation=Native->Prepare(document);
            if(!operation)throw std::invalid_argument("The native Virtual PCI provider did not create an owned operation");
            auto revision=Unsigned(Record.at("Revision"));if(revision==UINT64_MAX)throw std::overflow_error("Virtual PCI revision exhausted");
            auto history=Record.at("SeenRequests");if(history.size()>=1024)throw std::overflow_error("The Virtual PCI request history for this epoch is full; create a new runtime epoch before more mutations");
            history.push_back(id);
            Record={{"Version",1},{"Phase","Intent"},{"Revision",revision+1},{"Epoch",Epoch},{"RequestId",id},
                {"Request",request},{"Before",FromVirtualPciConfiguration(Active)},{"After",FromVirtualPciConfiguration(after)},
                {"NativeOperation",operation->Describe()},{"SeenRequests",std::move(history)}};
            RecoveredWithoutHandle=false;DispatchAttempted=false;
            Publish();Record["Phase"]="Submitted";Publish();
            Pending=std::move(operation);HRESULT accepted=E_FAIL;
            try {DispatchAttempted=true;accepted=Pending->Submit();}
            catch(...) {return Visible("Native submit raised an exception; outcome unknown. Settle the retained handle before recovery.");}
            if(FAILED(accepted))
            {Record["HResult"]=static_cast<std::uint32_t>(accepted);Record["Phase"]="NativeFailed";}
            return Settle();
        }
    };
}
