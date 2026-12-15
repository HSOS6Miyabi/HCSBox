// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"
#include "HcsMigrationStoragePlan.h"

namespace NanaBox::HcsMigration::StorageGroup
{
// Protected broker receipt: no reopen for disk mutation and no authority
// reconstructed from JSON. The layer-store lock is held only through one
// short read/compare/flush/readback; it is not retained by a mirror.
class LocalReceiptStore
{
    std::string Session;
    std::filesystem::path Path(HcsLayers::Store const& store)const
    {return store.RootPath()/(std::wstring(L"migration-storage-")+winrt::to_hstring(Session).c_str()+L".json");}
    static void AdministrativeAcl(HANDLE file)
    {
        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR data=nullptr;
        winrt::check_win32(::GetSecurityInfo(file,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,nullptr,&acl,nullptr,&data));
        struct Free{PSECURITY_DESCRIPTOR Value;~Free(){::LocalFree(Value);}} free{data};
        if(!CheckpointArtifacts::Trusted(owner)||!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied();
        constexpr DWORD write=GENERIC_WRITE|GENERIC_ALL|WRITE_DAC|WRITE_OWNER|DELETE|
            FILE_WRITE_DATA|FILE_APPEND_DATA|FILE_WRITE_ATTRIBUTES|FILE_WRITE_EA|FILE_DELETE_CHILD;
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* raw=nullptr;winrt::check_bool(::GetAce(acl,i,&raw));
            auto const* header=static_cast<ACE_HEADER const*>(raw);
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
            auto* allow=static_cast<ACCESS_ALLOWED_ACE*>(raw);
            if((allow->Mask&write)&&!CheckpointArtifacts::Trusted(&allow->SidStart))throw winrt::hresult_access_denied();
        }
    }
    static Json ReadPath(std::filesystem::path const& path)
    {
        winrt::handle f(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(f.get()==INVALID_HANDLE_VALUE)
        {
            auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return nullptr;
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        AdministrativeAcl(f.get());auto stamp=CheckpointArtifacts::Inspect(f.get());
        if(!stamp.Length||stamp.Length>4*1024*1024)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        std::string value(static_cast<std::size_t>(stamp.Length),'\0');DWORD got=0;
        winrt::check_bool(::ReadFile(f.get(),value.data(),static_cast<DWORD>(value.size()),&got,nullptr));
        if(got!=value.size())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        return Json::parse(value,[](int depth,Json::parse_event_t,Json&)
        {if(depth>16)throw winrt::hresult_invalid_argument();return true;});
    }
public:
    explicit LocalReceiptStore(std::string session):Session(std::move(session))
    {Require(Guid(Session));}
    Json Read()const
    {
        HcsLayers::Store store(HcsLayers::Store::OpenMode::Existing);
        if(!store.Exists())return nullptr;
        auto root=RuntimeStorage::RequireProtectedStorage(store.RootPath());AdministrativeAcl(root.get());
        return ReadPath(Path(store));
    }
    void Publish(Json const& expected,Json const& next)const
    {
        HcsLayers::Store store;
        auto root=RuntimeStorage::RequireProtectedStorage(store.RootPath());AdministrativeAcl(root.get());
        auto path=Path(store);
        if(next.at("Destination").at("SessionId")!=Session||ReadPath(path)!=expected)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        store.WriteMetadata(path,next);
        if(ReadPath(path)!=next)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
}
