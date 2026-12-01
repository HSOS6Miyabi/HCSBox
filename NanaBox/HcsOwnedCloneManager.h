// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsCloneRequest.h"
#include "HcsLayerStore.h"
#include "HcsNamespaceApi.h"
#include "HcsOperationWorkflow.h"
#include <functional>

namespace NanaBox::HcsClones
{
// Called exclusively by the registered runtime's serialized owner queue. No
// caller-provided native handle, path, native document, or guest data is used.
class OwnedCloneManager
{
    std::string Name,Namespace,Epoch;
    HCS_SYSTEM System=nullptr;
    std::unique_ptr<HcsWorkflows::Operation> Pending;
    winrt::handle StatePin;
    bool Submitted=false;
    static constexpr wchar_t CatalogName[]=L"clone-templates.json";
    static Json Read(HcsLayers::Store& store)
    {
        auto path=store.RootPath()/CatalogName;
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return {{"Version",1},{"Revision",0},{"Templates",Json::array()}};winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        if(!value.is_object()||value.size()!=3||value.at("Version")!=1||!value.at("Templates").is_array()||value.at("Templates").size()>256)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        (void)HcsLayers::Unsigned(value.at("Revision"));std::set<std::string> ids;
        for(auto const& item:value.at("Templates"))
        {
            // Existing eight-field entries remain inspectable; they cannot
            // prove the original payload and therefore cannot authorize replay.
            if(!item.is_object()||(item.size()!=8&&item.size()!=9)||(item.size()==9&&!item.contains("Request")))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            auto id=CanonicalNativeCheckpointId(item.at("Id").get<std::string>());
            if(!ids.emplace(id).second)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            (void)CanonicalNativeCheckpointId(item.at("SourceRuntimeId").get<std::string>());
            (void)CanonicalNativeCheckpointId(item.at("RequestId").get<std::string>());
            auto phase=item.at("Phase").get<std::string>();
            if(phase!="Pending"&&phase!="Ready"&&phase!="Uncertain")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            if(!item.at("SourceKernelId").is_string()||!item.at("NamespaceId").is_string()||item.at("ExpectedSourceState")!="Paused"||
                HcsLayers::Unsigned(item.at("HResult"))>UINT32_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            if(item.contains("Request"))
            {
                auto request=Parse(item.at("Request"));
                if(request.Operation!=Action::SaveAsTemplate||MutationPayload(request)!=item.at("Request")||
                    request.RequestId!=item.at("RequestId").get<std::string>()||request.RuntimeId!=item.at("SourceRuntimeId").get<std::string>()||
                    request.ExpectedState!=item.at("ExpectedSourceState").get<std::string>())
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            }
        }
        return value;
    }
    static void Publish(HcsLayers::Store& store,Json& value)
    {
        auto revision=HcsLayers::Unsigned(value.at("Revision"));if(revision==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        value["Revision"]=revision+1;store.WriteMetadata(store.RootPath()/CatalogName,value);
        if(Read(store)!=value)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    Json Query()
    {
        HcsWorkflows::Operation operation;winrt::check_hresult(::HcsGetComputeSystemProperties(System,operation.get(),L"{}"));operation.MarkSubmitted();
        HcsWorkflows::Document document;winrt::check_hresult(operation.Wait(5000,document));auto properties=document.Parse();
        if(properties.value("SystemType",std::string())!="VirtualMachine"||
            CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=Epoch||
            (properties.contains("Id")&&properties.at("Id")!=Name))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The selected HCS source epoch has changed.");
        return properties;
    }
    bool Matches(Json const& item)const
    {return item.at("SourceRuntimeId")==Epoch&&item.at("SourceKernelId")==Name&&item.at("NamespaceId")==Namespace;}
    Json Visible(Json const& catalog)const
    {
        auto items=Json::array();for(auto const& item:catalog.at("Templates"))if(Matches(item))items.push_back(item);
        return {{"Version",1},{"Success",true},{"Revision",catalog.at("Revision")},{"Templates",items}};
    }
public:
    OwnedCloneManager(std::string const& name,std::string const& epoch,std::string const& namespaceId):Name(name),Namespace(namespaceId),Epoch(CanonicalNativeCheckpointId(epoch))
    {
        winrt::check_hresult(HcsNamespaceApi::Instance().Open(Namespace,Name,&System));
        try{(void)Query();}catch(...){::HcsCloseComputeSystem(System);System=nullptr;throw;}
    }
    ~OwnedCloneManager(){Pending.reset();if(System)::HcsCloseComputeSystem(System);}
    OwnedCloneManager(OwnedCloneManager const&)=delete;OwnedCloneManager& operator=(OwnedCloneManager const&)=delete;
    bool HasSubmitted()const noexcept{return Submitted;}
    Json Execute(Request const& request,bool safeHardware,std::function<void()> const& requireNewSubmission={})
    {
        if(request.RuntimeId!=Epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto properties=Query();auto state=properties.value("State",std::string());HcsLayers::Store store;auto catalog=Read(store);
        if(Pending)
        {
            HcsWorkflows::Document completion;auto status=Pending->Result(completion);
            bool unfinished=status==E_PENDING||status==HRESULT_FROM_WIN32(ERROR_TIMEOUT)||
                status==static_cast<HRESULT>(0x80370117)||status==static_cast<HRESULT>(0x80370118);
            if(!unfinished)
            {
                if(SUCCEEDED(status)&&state!="SavedAsTemplate")status=HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
                for(auto& item:catalog["Templates"])if(Matches(item)&&item.at("Phase")!="Ready")
                {item["Phase"]=SUCCEEDED(status)?"Ready":"Uncertain";item["HResult"]=static_cast<std::uint32_t>(status);}
                Publish(store,catalog);Pending.reset();
            }
        }
        if(request.Operation==Action::List)return Visible(catalog);
        if(request.Operation==Action::Inspect)
        {
            for(auto const& item:catalog.at("Templates"))if(Matches(item)&&item.at("Id")==request.TemplateId)
                return {{"Version",1},{"Success",true},{"Template",item},{"SourceState",state},{"NativeSourceRetained",true}};
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        }
        bool retained=false;for(auto const& item:catalog.at("Templates"))if(Matches(item))retained=true;
        if(request.Operation==Action::Plan)
            return {{"Version",1},{"Success",true},{"Revision",catalog.at("Revision")},{"SourceRuntimeId",Epoch},{"SourceState",state},
                {"SaveAsTemplateEligible",safeHardware&&state=="Paused"&&!Submitted&&!retained},{"RequireConfirmation",true},{"HasRetainedTemplateOperation",retained},
                {"SourceSideEffect","HCS saves device state and changes the paused source to SavedAsTemplate. This runtime then permits inspection and termination only."},
                {"PrepareForCloneSupported",false},{"LiveCloneCreateSupported",false},
                {"CloneCreateLimitation","A live template alone does not provide independent writable storage or a target admission. Use the managed stopped-source clone workflow."}};
        // Epoch/identity were checked above. A lost successful response must
        // still be retrievable using the original (now stale) catalog revision.
        // Current-state admission applies only to a new submission.
        for(auto const& item:catalog.at("Templates"))if(Matches(item)&&item.at("RequestId")==request.RequestId)
        {
            if(!item.contains("Request"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"This retained legacy request has no payload witness. Inspect its template instead of resubmitting it.");
            if(item.at("Request")!=MutationPayload(request))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"This request ID is already bound to a different template payload.");
            return {{"Version",1},{"Success",item.at("Phase")=="Ready"},{"Duplicate",true},{"Template",item},{"Revision",catalog.at("Revision")}};
        }
        if(request.Operation==Action::CloneCreate)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Live template clone creation has no safe independent-storage admission. Use the stopped-source clone workflow.");
        if(request.Operation==Action::PrepareForClone)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"The installed public HCS SDK exposes no supported PrepareForClone API. No source-state change was attempted.");
        if(requireNewSubmission)requireNewSubmission();
        if(!safeHardware)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Template save requires supported hardware without GPU assignment, pass-through devices, or opaque HCS settings.");
        if(catalog.at("Revision")!=request.ExpectedRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        // A retained request is never submitted a second time, including after
        // a client timeout or an unconfirmed native completion.
        for(auto const& item:catalog.at("Templates"))if(Matches(item))
        {
            throw winrt::hresult_error(E_PENDING,L"This source already has a retained template operation; inspect it before continuing.");
        }
        if(Submitted||state!="Paused"||request.ExpectedState!=state||!request.Confirmed)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"Pause the source and confirm that exact pre-state before template save.");
        if(catalog.at("Templates").size()>=256)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
        auto id=HcsNamespaceIdentity::NewKernelId();auto path=store.RootPath()/(L"template-"+std::wstring(winrt::to_hstring(id))+L".vmrs");
        // Persist intent before creating a file or invoking a state-changing API.
        catalog["Templates"].push_back({{"Id",id},{"SourceKernelId",Name},{"NamespaceId",Namespace},{"SourceRuntimeId",Epoch},
            {"RequestId",request.RequestId},{"ExpectedSourceState",state},{"Request",MutationPayload(request)},{"Phase","Pending"},{"HResult",0}});Publish(store,catalog);
        auto& entry=catalog["Templates"].back();HRESULT status=E_FAIL;
        try
        {
            winrt::check_hresult(::HcsCreateEmptyRuntimeStateFile(path.c_str()));StatePin=RuntimeStorage::RequireProtectedStorage(path);
            Pending=std::make_unique<HcsWorkflows::Operation>();
            // Recheck on the same retained handle immediately before submission.
            if(Query().value("State",std::string())!=state)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Json options={{"SaveType","AsTemplate"},{"SaveStateFilePath",winrt::to_string(path.wstring())}};
            Submitted=true;status=::HcsSaveComputeSystem(System,Pending->get(),winrt::to_hstring(options.dump()).c_str());winrt::check_hresult(status);
            Pending->MarkSubmitted();HcsWorkflows::Document document;status=Pending->Wait(10000,document);winrt::check_hresult(status);
            if(Query().value("State",std::string())!="SavedAsTemplate")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING));
            Pending.reset();entry["Phase"]="Ready";entry["HResult"]=0;Publish(store,catalog);
            return {{"Version",1},{"Success",true},{"Template",entry},{"Revision",catalog.at("Revision")},{"SourceState","SavedAsTemplate"},{"CloneCreated",false}};
        }
        catch(...)
        {
            auto error=winrt::to_hresult();entry["Phase"]="Uncertain";entry["HResult"]=static_cast<std::uint32_t>(error);
            Publish(store,catalog);throw;
        }
    }
};
}
