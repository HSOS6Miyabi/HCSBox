// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsOwnedMigrationManager.h"
#include "ConfigurationManager.h"
#include "CheckpointArtifactConfiguration.h"

namespace NanaBox::HcsMigration
{
// This is administrative provisioning, never a VM guest/request document.
// Both hosts independently provision the same binding and each other's identity.
struct PeerBinding
{
    std::string SessionId,SourceRuntimeId,SourceNamespaceId,SourceKernelId;
    std::string TargetId,TargetNamespaceId,TargetKernelId;
    std::uint32_t NativeSessionId=0;
    Json Describe() const
    {return {{"SessionId",SessionId},{"SourceRuntimeId",SourceRuntimeId},{"SourceNamespaceId",SourceNamespaceId},
        {"SourceKernelId",SourceKernelId},{"TargetId",TargetId},{"TargetNamespaceId",TargetNamespaceId},
        {"TargetKernelId",TargetKernelId},{"NativeSessionId",NativeSessionId}};}
    static PeerBinding Parse(Json const& v)
    {
        if(!v.is_object()||v.size()!=8)throw winrt::hresult_invalid_argument();
        PeerBinding b;
        b.SessionId=CanonicalNativeCheckpointId(v.at("SessionId").get<std::string>());
        b.SourceRuntimeId=CanonicalNativeCheckpointId(v.at("SourceRuntimeId").get<std::string>());
        b.SourceNamespaceId=CanonicalNativeCheckpointId(v.at("SourceNamespaceId").get<std::string>());
        b.SourceKernelId=CanonicalNativeCheckpointId(v.at("SourceKernelId").get<std::string>());
        b.TargetId=CanonicalNativeCheckpointId(v.at("TargetId").get<std::string>());
        b.TargetNamespaceId=CanonicalNativeCheckpointId(v.at("TargetNamespaceId").get<std::string>());
        b.TargetKernelId=CanonicalNativeCheckpointId(v.at("TargetKernelId").get<std::string>());
        auto n=HcsLayers::Unsigned(v.at("NativeSessionId"));if(!n||n>UINT32_MAX)throw winrt::hresult_invalid_argument();
        b.NativeSessionId=static_cast<std::uint32_t>(n);
        if(b.SourceKernelId==b.TargetKernelId)throw winrt::hresult_invalid_argument();
        return b;
    }
};
class PeerEnrollment
{
    PeerBinding Scope;
    std::string LocalIdentity,RemoteIdentity,EnrolledRole;
    std::filesystem::path Configuration;
    Json Disks;
public:
    PeerBinding const& Binding()const noexcept{return Scope;}
    std::string const& Role()const noexcept{return EnrolledRole;}
    std::string const& LocalCertificateSha256()const noexcept{return LocalIdentity;}
    std::string const& RemoteCertificateSha256()const noexcept{return RemoteIdentity;}
    std::filesystem::path const& ConfigurationPath()const noexcept{return Configuration;}
    Json const& DiskBindings()const noexcept{return Disks;}
    void ClaimChannel(std::string const& purpose)const
    {
        HostCpuGroups::RequireAdministrator();
        if(purpose!="Control"&&purpose!="Memory")throw winrt::hresult_invalid_argument();
        HcsLayers::Store store;CheckpointArtifacts::CreationSecurity security;
        auto path=store.RootPath()/(std::wstring(L"migration-claim-")+winrt::to_hstring(Scope.SessionId).c_str()+L"-"+
            winrt::to_hstring(EnrolledRole).c_str()+L"-"+winrt::to_hstring(purpose).c_str()+L".json");
        winrt::handle file(::CreateFileW(path.c_str(),GENERIC_WRITE,0,&security.Attributes,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        auto text=Json{{"Version",1},{"Binding",Scope.Describe()},{"Role",EnrolledRole},{"Purpose",purpose}}.dump();
        DWORD written=0;winrt::check_bool(::WriteFile(file.get(),text.data(),static_cast<DWORD>(text.size()),&written,nullptr));
        if(written!=text.size())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        winrt::check_bool(::FlushFileBuffers(file.get()));
    }
    // Read only from the protected administrative store, by canonical target ID.
    static PeerEnrollment Load(std::string const& target,bool existingStoreOnly=false)
    {
        HostCpuGroups::RequireAdministrator();
        auto id=CanonicalNativeCheckpointId(target);
        HcsLayers::Store store(existingStoreOnly?HcsLayers::Store::OpenMode::Existing:HcsLayers::Store::OpenMode::Create);
        if(!store.Exists())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
        auto path=store.RootPath()/(std::wstring(L"migration-peer-")+winrt::to_hstring(id).c_str()+L".json");
        auto ancestors=CheckpointArtifacts::PinAncestors(path);
        auto v=Json::parse(RuntimeStorage::ReadProtectedText(path,1024*1024));
        if(!v.is_object()||v.size()!=7||v.at("Version")!=1||(v.at("Role")!="Destination"&&v.at("Role")!="Source"))throw winrt::hresult_invalid_argument();
        PeerEnrollment e;e.EnrolledRole=v.at("Role").get<std::string>();e.Scope=PeerBinding::Parse(v.at("Binding"));if(e.Scope.TargetId!=id)throw winrt::hresult_access_denied();
        auto certificate=[](Json const& item)
        {
            auto s=item.get<std::string>();if(s.size()!=64||s.find_first_not_of("0123456789abcdef")!=s.npos)throw winrt::hresult_invalid_argument();return s;
        };
        e.LocalIdentity=certificate(v.at("LocalCertificateSha256"));e.RemoteIdentity=certificate(v.at("RemoteCertificateSha256"));
        if(e.LocalIdentity==e.RemoteIdentity)throw winrt::hresult_access_denied();
        e.Configuration=CheckpointArtifacts::Canonical(v.at("ConfigurationPath").get<std::string>());
        e.Disks=v.at("DiskBindings");if(!e.Disks.is_array()||e.Disks.empty()||e.Disks.size()>64)throw winrt::hresult_invalid_argument();
        std::set<std::wstring> paths;std::set<std::string> identities;
        for(auto const& d:e.Disks)
        {
            if(!d.is_object()||d.size()!=2)throw winrt::hresult_invalid_argument();
            auto p=CheckpointArtifacts::Canonical(d.at("Path").get<std::string>());
            auto identity=d.at("BackingIdentity").get<std::string>();
            if(identity.empty()||identity.size()>256||!paths.emplace(p).second||!identities.emplace(identity).second)throw winrt::hresult_invalid_argument();
        }
        return e;
    }
};
}
