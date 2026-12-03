// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowSandbox.h"

namespace NanaBox::WcowSandbox
{
// UI enrolls only managed WCIFS layer IDs. No host folder/file path is accepted.
inline Json Execute(Json const& input)
{
    if(!input.is_object()||input.dump().size()>32768||input.at("Version")!=1)throw winrt::hresult_invalid_argument();
    auto action=input.at("Action").get<std::string>();bool list=action=="WcowSandboxList",create=action=="WcowSandboxCreate",
        destroy=action=="WcowSandboxDelete",recover=action=="WcowSandboxRecoverMetadata";
    if(!list&&!create&&!destroy&&!recover)throw winrt::hresult_invalid_argument();
    for(auto const& [key,value]:input.items())
        if(key!="Version"&&key!="Action"&&!(create&&(key=="LayerIds"||key=="ExpectedLayerRevision"))&&
            !((destroy||recover)&&(key=="SandboxId"||key=="ExpectedRevision")))throw winrt::hresult_invalid_argument();
    Store store;
    if(list)
    {
        Json items=Json::array();
        for(auto const& entry:std::filesystem::directory_iterator(store.RootPath()))
        {
            auto name=winrt::to_string(entry.path().filename().wstring());constexpr char prefix[]="wcow-sandbox.";
            if(name.size()!=sizeof(prefix)-1+36+5||name.compare(0,sizeof(prefix)-1,prefix)||name.substr(name.size()-5)!=".json")continue;
            auto id=name.substr(sizeof(prefix)-1,36);items.push_back(Read(store,id));
            if(items.size()>4096)throw winrt::hresult_invalid_argument();
        }
        return {{"Version",1},{"Success",true},{"Items",items},{"LayerRevision",store.Read().Snapshot().at("Revision")}};
    }
    if(create)
    {
        if(HcsLayers::Unsigned(input.at("ExpectedLayerRevision"))!=HcsLayers::Unsigned(store.Read().Snapshot().at("Revision")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto id=Create(store,input.at("LayerIds").get<std::vector<std::string>>());
        return {{"Version",1},{"Success",true},{"SandboxId",id},{"Record",Read(store,id)}};
    }
    auto id=input.at("SandboxId").get<std::string>();auto row=Read(store,id);
    if(row.is_null()||HcsLayers::Unsigned(input.at("ExpectedRevision"))!=HcsLayers::Unsigned(row.at("Revision")))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if(destroy)Destroy(store,ReadProof(store,id));else if(row.at("Phase")=="Referencing")RecoverMetadata(store,id);else RecoverDeleted(store,id);
    return {{"Version",1},{"Success",true},{"SandboxId",id},{"Record",Read(store,id)}};
}
}
