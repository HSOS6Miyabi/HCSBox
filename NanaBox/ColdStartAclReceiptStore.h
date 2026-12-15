// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ColdStartAclReceipt.h"
#include "DelegatedColdStartStorage.h"
#include "CheckpointArtifactFile.h"
#include "NativeCheckpointRequest.h"
#include "HcsNamespaceIdentity.h"
#include <filesystem>
#include <memory>
#include <string>

namespace NanaBox::DelegatedColdStart
{
// Only the existing delegated owner startup holds this object, while it
// retains exact stopped HCS ownership. Both the path-derived enrollment and
// all VM identities come from the independently validated protected store.
class ProtectedColdStartAclJournal
{
    using Json=AclEvidence::Json;
    std::filesystem::path Path;
    StoragePin Parent;
    std::unique_ptr<AclEvidence::Journal> Ledger;
    static constexpr DWORD Limit=8*1024*1024;

    Json Read()const
    {
        auto a=::GetFileAttributesW(Path.c_str());
        if(a==INVALID_FILE_ATTRIBUTES)
        {
            auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return nullptr;
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        StoragePin exact(Path,false);
        auto bytes=RuntimeStorage::ReadProtectedText(Path,Limit);
        if(bytes.empty())throw winrt::hresult_access_denied();
        return Json::parse(bytes,[](int depth,Json::parse_event_t,Json&)
        {if(depth>12)throw winrt::hresult_access_denied();return true;});
    }
    void Write(Json const& expected,Json const& next)const
    {
        if(Read()!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto bytes=next.dump();if(bytes.size()>Limit)throw winrt::hresult_invalid_argument();
        auto temp=Path;temp+=L".new-"+std::wstring(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId()));
        CheckpointArtifacts::CreationSecurity security;
        winrt::handle f(::CreateFileW(temp.c_str(),GENERIC_WRITE,0,&security.Attributes,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(f.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        struct DeleteOwnedTemporary
        {
            std::filesystem::path const& Path;
            winrt::handle& Handle;
            ~DeleteOwnedTemporary(){Handle.close();(void)::DeleteFileW(Path.c_str());}
        } remove{temp,f};
        DWORD written=0;winrt::check_bool(::WriteFile(f.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr));
        if(written!=bytes.size())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        winrt::check_bool(::FlushFileBuffers(f.get()));f.close();
        // Write-through same-directory publication under retained VM-owner
        // serialization. Never replace an unexpectedly competing receipt.
        if(Read()!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        DWORD flags=MOVEFILE_WRITE_THROUGH|(expected.is_null()?0:MOVEFILE_REPLACE_EXISTING);
        winrt::check_bool(::MoveFileExW(temp.c_str(),Path.c_str(),flags));
    }
public:
    ProtectedColdStartAclJournal(std::filesystem::path const& snapshot,HcsNamespaceIdentity const& identity):
        Parent(snapshot.parent_path(),true)
    {
        auto managed=CanonicalNativeCheckpointId(winrt::to_string(snapshot.stem().wstring()));
        auto kernel=CanonicalNativeCheckpointId(identity.KernelId);
        auto ns=identity.NamespaceId.empty()?std::string():CanonicalNativeCheckpointId(identity.NamespaceId);
        if(snapshot.extension()!=L".7b"||!identity.HasKernelId())throw winrt::hresult_access_denied();
        // This is never a caller path. It is adjacent to the supervisor's
        // exact protected registration file, with no other user input.
        Path=snapshot.parent_path()/(L"cold-start-acl-"+std::wstring(winrt::to_hstring(managed))+L".json");
        Json scope{{"ManagedId",managed},{"NamespaceId",ns},{"KernelId",kernel}};
        Ledger=std::make_unique<AclEvidence::Journal>(std::move(scope),[this](){return Read();},
            [this](Json const& previous,Json const& value){Write(previous,value);});
    }
    ProtectedColdStartAclJournal(ProtectedColdStartAclJournal const&)=delete;
    ProtectedColdStartAclJournal& operator=(ProtectedColdStartAclJournal const&)=delete;
    AclEvidence::Journal& Get()const{return *Ledger;}
};
}
