// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemDependencies.h"
#include "HcsHostedSystemMutationGate.h"
#include "HostedDeviceToolQuiescence.h"
namespace NanaBox::HostedSystems
{
// Final worker authority: resolve only protected creation/dependency records,
// never a UI managed-id parameter. Store is released before worker effects;
// the per-parent gate remains held through transition-state publication.
class ParentMutationGuard
{
    std::unique_ptr<MutationGate> Gate;
public:
    template<class Configuration> ParentMutationGuard(Configuration const& configuration,std::wstring const& snapshotPath)
    {
        configuration.HcsIdentity.Validate();HcsLayers::Store store;
        auto namespaceId=configuration.HcsIdentity.NamespaceId;
        auto kernel=configuration.HcsIdentity.KernelName(configuration.Name);
        auto snapshot=std::filesystem::absolute(snapshotPath).lexically_normal();
        std::set<std::string> managed;
        auto match=[&](Json const& p)
        {
            if(p.at("NamespaceId")==namespaceId&&p.at("KernelId")==kernel)
            {
                if(p.at("NativeOwner")!="NanaBox.Wcow."+p.at("ManagedId").get<std::string>()+"."+p.at("KernelId").get<std::string>())
                    throw winrt::hresult_access_denied();
                managed.emplace(HcsContainers::Id(p.at("ManagedId")));
            }
        };
        auto dependencies=Dependencies::Read(store);
        for(auto const& child:dependencies.Snapshot().at("Children"))
            if(child.at("Phase")!="Released")match(child.at("Parent"));
        unsigned count=0;
        for(auto const& entry:std::filesystem::directory_iterator(store.RootPath()))
        {
            auto name=winrt::to_string(entry.path().filename().wstring());
            if(name=="wcow-tool-packages.json"||name=="wcow-device-reservations.json")
            {
                auto packages=Json::parse(RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
                if(packages.at("Version")!=1||!packages.at("Rows").is_array()||packages.at("Rows").size()>4096)
                    throw winrt::hresult_access_denied();
                for(auto const& tool:packages.at("Rows"))match(tool.at("Identity").at("Parent"));
            }
            if(name.rfind("wcow-tool.",0)==0&&entry.path().extension()==L".json")
            {
                auto tool=Json::parse(RuntimeStorage::ReadProtectedText(entry.path(),1024*1024));
                if(tool.at("Version")!=1)throw winrt::hresult_access_denied();
                match(tool.at("Identity").at("Parent"));
            }
            if(name.rfind("wcow-parent.",0)!=0||name.size()<5||name.substr(name.size()-5)!=".json")continue;
            if(++count>4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_NAMES));
            auto record=Json::parse(RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
            auto const& binding=record.at("ConfigBinding");
            auto recorded=std::filesystem::absolute(std::filesystem::path(winrt::to_hstring(binding.at("SnapshotPath").get<std::string>()).c_str())).lexically_normal();
            if(!::_wcsicmp(recorded.c_str(),snapshot.c_str()))
            {
                if(binding.at("CreatorRole")!="WcowUtilityVm"||binding.at("ManagedId")!=record.at("Parent").at("ManagedId"))
                    throw winrt::hresult_access_denied();
                managed.emplace(HcsContainers::Id(binding.at("ManagedId")));
            }
            else match(record.at("Parent"));
        }
        if(managed.size()>1)throw winrt::hresult_access_denied();
        if(!managed.empty())
        {
            Gate=std::make_unique<MutationGate>(*managed.begin());
            dependencies.RequireParentQuiescent(*managed.begin());
            HostedDeviceToolShare::RequireQuiescent(store,*managed.begin());
        }
    }
    ParentMutationGuard(ParentMutationGuard const&)=delete;
    ParentMutationGuard& operator=(ParentMutationGuard const&)=delete;
};
}
