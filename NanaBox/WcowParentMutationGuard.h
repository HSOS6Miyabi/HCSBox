// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"
#include "HcsOperationWorkflow.h"
#include <Mile.Helpers.h>
#include <memory>
#include <ShlObj.h>

namespace NanaBox::WcowParentPublication
{
// Generic mutators acquire this BEFORE preparing or submitting an operation and
// retain it through native completion. The publisher acquires the same gate.
// Dedicated guest-storage mutators are separately authorized by ParentLease,
// slots, protected receipts and GCS; they also retain this runtime gate.
class NativeMutationGate
{
    winrt::handle Mutex;
    bool Held=false;
public:
    explicit NativeMutationGate(std::string runtime)
    {
        runtime=CanonicalNativeCheckpointId(runtime);
        Mutex.attach(::CreateMutexW(nullptr,FALSE,winrt::to_hstring("Global\\NanaBox.WcowNative."+runtime).c_str()));
        winrt::check_pointer(Mutex.get());auto result=::WaitForSingleObject(Mutex.get(),0);
        if(result!=WAIT_OBJECT_0&&result!=WAIT_ABANDONED)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        Held=true;
    }
    ~NativeMutationGate(){if(Held)::ReleaseMutex(Mutex.get());}
    NativeMutationGate(NativeMutationGate const&)=delete;
};
inline nlohmann::json Basic(HCS_SYSTEM system)
{
    HcsWorkflows::Operation operation;
    winrt::check_hresult(::HcsGetComputeSystemProperties(system,operation.get(),L"{\"PropertyTypes\":[\"Basic\"]}"));
    operation.MarkSubmitted();HcsWorkflows::Document result;
    winrt::check_hresult(operation.Wait(10000,result));return result.Parse();
}
inline void RejectPublished(nlohmann::json const& basic)
{
    auto runtime=CanonicalNativeCheckpointId(basic.at("RuntimeId").get<std::string>());
    for(auto folder:{FOLDERID_ProgramData,FOLDERID_ProgramFiles})
    {
        PWSTR raw=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(folder,KF_FLAG_DEFAULT,nullptr,&raw));
        auto cleanup=Mile::ScopeExitTaskHandler([&](){::CoTaskMemFree(raw);});
        auto root=std::filesystem::path(raw)/L"NanaBox.HcsLayers";
        auto attrs=::GetFileAttributesW(root.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND)continue;winrt::throw_last_error();}
        auto pin=RuntimeStorage::RequireProtectedStorage(root);
        for(auto const& entry:std::filesystem::directory_iterator(root))
        {
            auto name=entry.path().filename().wstring();auto suffix=L"."+std::wstring(winrt::to_hstring(runtime))+L".json";
            bool intent=name.rfind(L"wcow-create.",0)==0&&entry.path().extension()==L".json";
            bool publication=name.rfind(L"wcow-parent.",0)==0&&name.size()>=suffix.size()&&name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0;
            if(!intent&&!publication)continue;
            auto record=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
            if(intent)
            {
                if(record.value("Phase",std::string())=="CreateIntent"&&record.at("KernelId")==basic.at("Id")&&
                    record.at("CreateDocument").at("Owner")==basic.at("Owner"))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Utility VM creation is pending or uncertain. Device mutation cannot replace its creation evidence.");
                continue;
            }
            auto const& parent=record.at("Parent");
            if(parent.at("KernelId")==basic.at("Id")&&parent.at("NativeOwner")==basic.at("Owner")&&
                CanonicalNativeCheckpointId(parent.at("Instance").at("RuntimeId").get<std::string>())==runtime)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                    L"This VM is a container host. Release hosted children and retire its parent publication before changing devices.");
        }
    }
}
class GenericMutation
{
    std::unique_ptr<NativeMutationGate> Gate;
public:
    explicit GenericMutation(HCS_SYSTEM system)
    {
        auto basic=Basic(system);Gate=std::make_unique<NativeMutationGate>(basic.at("RuntimeId").get<std::string>());
        auto current=Basic(system);
        if(current.at("Id")!=basic.at("Id")||current.at("Owner")!=basic.at("Owner")||current.at("RuntimeId")!=basic.at("RuntimeId"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        RejectPublished(current);
    }
};
}
