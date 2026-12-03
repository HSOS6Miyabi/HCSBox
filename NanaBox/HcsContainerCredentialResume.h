// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerConfiguration.h"
#include "HcsContainerCredentialGuard.h"
#include "HcsLayerStore.h"

namespace NanaBox::ContainerCCG
{
// Desired credential authority during old-consumer -> new-consumer transfer.
// Callers hold the same exclusive HCS store lock throughout each transaction.
class ResumeStore
{
    HcsLayers::Store& Store;Json Value;
    static Json Empty(){return {{"Version",1},{"Revision",0},{"Transfers",Json::array()}};}
    static void Validate(Json const& value)
    {
        HcsContainers::Fields(value,{"Version","Revision","Transfers"});
        if(HcsLayers::Unsigned(value.at("Version"))!=1||!value.at("Transfers").is_array()||value.at("Transfers").size()>4096)throw std::runtime_error("Invalid credential resume catalog");
        (void)HcsLayers::Unsigned(value.at("Revision"));std::set<std::string> children,nonces;
        for(auto const& row:value.at("Transfers"))
        {
            HcsContainers::Fields(row,{"Nonce","ContainerId","OldEpoch","OwnerSid","OldLease","CcgId","CcgEpoch","Stage","NewEpoch","NewRuntimeId"});
            for(auto key:{"Nonce","ContainerId","OldEpoch","OldLease","CcgEpoch"})(void)HcsContainers::Id(row.at(key));
            if(!children.emplace(row.at("ContainerId").get<std::string>()).second||!nonces.emplace(row.at("Nonce").get<std::string>()).second)throw std::runtime_error("Duplicate credential resume authority");
            (void)Identifier(row.at("CcgId").get<std::string>());(void)Identifier(row.at("OwnerSid").get<std::string>());
            auto stage=row.at("Stage").get<std::string>();
            if(stage!="Prepared"&&stage!="OldReleased"&&stage!="MayCreate"&&stage!="Complete")throw std::runtime_error("Invalid credential resume stage");
            if(stage=="Complete")
            {(void)HcsContainers::Id(row.at("NewEpoch"));(void)HcsContainers::Id(row.at("NewRuntimeId"));if(row.at("NewEpoch")==row.at("OldEpoch"))throw std::runtime_error("Credential resume did not create a new epoch");}
            else if(row.at("NewEpoch")!=""||row.at("NewRuntimeId")!="")throw std::runtime_error("Unsettled credential resume has fabricated native evidence");
        }
    }
    Json Read()
    {
        auto path=Store.RootPath()/L"ccg-credential-resumes.json";
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES){if(::GetLastError()==ERROR_FILE_NOT_FOUND)return Empty();winrt::throw_last_error();}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));Validate(value);return value;
    }
    void Save()
    {
        auto revision=HcsLayers::Unsigned(Value.at("Revision"));if(revision==UINT64_MAX)throw std::runtime_error("Credential resume revision exhausted");
        Value["Revision"]=revision+1;Validate(Value);Store.WriteMetadata(Store.RootPath()/L"ccg-credential-resumes.json",Value);
        if(Read()!=Value)throw std::runtime_error("Credential resume publication is unverified");
    }
public:
    explicit ResumeStore(HcsLayers::Store& store):Store(store),Value(Read()){}
    Json* Pending(std::string const& child,std::string const& owner)
    {
        for(auto& row:Value["Transfers"])if(row.at("ContainerId")==child&&row.at("Stage")!="Complete")
        {if(row.at("OwnerSid")!=owner)throw std::runtime_error("Credential resume belongs to another owner");return &row;}return nullptr;
    }
    Json& Begin(Json const& item,Json const& consumer,std::string const& owner)
    {
        if(Pending(item.at("Id").get<std::string>(),owner))throw std::runtime_error("A credential resume transfer is already pending");
        if(consumer.at("Phase")!="Bound"||consumer.at("RuntimeId")==""||consumer.at("ContainerId")!=item.at("Id")||consumer.at("ContainerEpoch")!=item.at("Epoch")||
            consumer.at("KernelId")!=item.at("KernelId")||consumer.at("OwnerSid")!=owner||item.at("OwnerSid")!=owner)throw std::runtime_error("Only the exact known bound credential can resume");
        (void)HcsContainers::Id(consumer.at("RuntimeId"));
        Json row{{"Nonce",HcsNamespaceIdentity::NewKernelId()},{"ContainerId",item.at("Id")},{"OldEpoch",item.at("Epoch")},{"OwnerSid",owner},
            {"OldLease",consumer.at("Lease")},{"CcgId",consumer.at("CcgId")},{"CcgEpoch",consumer.at("CcgEpoch")},{"Stage","Prepared"},{"NewEpoch",""},{"NewRuntimeId",""}};
        for(auto& previous:Value["Transfers"])if(previous.at("ContainerId")==item.at("Id")){previous=std::move(row);Save();return previous;}
        Value["Transfers"].push_back(std::move(row));Save();return Value["Transfers"].back();
    }
    void Stage(Json& row,char const* stage){row["Stage"]=stage;Save();}
    static Json Consumers(HcsLayers::Store& store)
    {
        auto path=store.RootPath()/L"ccg-consumers.json";
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES){if(::GetLastError()==ERROR_FILE_NOT_FOUND)return Json::array();winrt::throw_last_error();}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        if(!value.is_array()||value.size()>4096)throw std::runtime_error("Credential consumers are unavailable");return value;
    }
    bool RecoverForItem(Json const& item,Json const& consumers,std::string const& owner)
    {
        auto* pending=Pending(item.at("Id").get<std::string>(),owner);if(!pending||pending->at("Stage")!="MayCreate"||item.at("Epoch")==pending->at("OldEpoch"))return false;
        auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));Json const* proof=nullptr;
        for(auto const& row:consumers)if(row.at("ContainerId")==item.at("Id")&&row.at("ContainerEpoch")==item.at("Epoch")&&row.at("Phase")=="Bound")
        {
            if(proof||row.at("OwnerSid")!=owner||row.at("KernelId")!=item.at("KernelId")||row.at("NamespaceId")!=config.NamespaceId||
                row.at("CcgId")!=pending->at("CcgId")||row.at("CcgEpoch")!=pending->at("CcgEpoch")||row.at("Lease")==pending->at("OldLease"))throw std::runtime_error("New credential resume consumer does not match its intent");
            (void)HcsContainers::Id(row.at("RuntimeId"));if(item.at("RuntimeId")!=""&&item.at("RuntimeId")!=row.at("RuntimeId"))throw std::runtime_error("Credential resume native runtime changed");proof=&row;
        }
        if(!proof)return false;
        (*pending)["Stage"]="Complete";(*pending)["NewEpoch"]=item.at("Epoch");(*pending)["NewRuntimeId"]=proof->at("RuntimeId");Save();return true;
    }
    void GuardStart(Json const& item,std::string const& owner)
    {
        auto* row=Pending(item.at("Id").get<std::string>(),owner);if(!row)return;
        if(row->at("Stage")=="MayCreate"||item.at("Epoch")!=row->at("OldEpoch")||(item.at("Phase")!="Stopped"&&item.at("Phase")!="Registered"))
            throw std::runtime_error("Credential resume creation is unresolved; inspect its exact owned consumer before starting");
    }
    void RequireNoPendingCreate(std::string const& child,std::string const& owner)
    {if(Pending(child,owner))throw std::runtime_error("A credential resume transfer blocks plain creation or explicit detach");}
    void RequireNoCredentialTransfer(Record const& credential)const
    {
        for(auto const& row:Value.at("Transfers"))if(row.at("CcgId")==credential.Id&&row.at("CcgEpoch")==credential.Epoch&&row.at("Stage")!="Complete")
            throw std::runtime_error("The credential is pinned by an unfinished resume transfer");
    }
    std::string Diagnostic(std::string const& credential,std::string const& epoch,std::string const& owner)const
    {
        std::string result;for(auto const& row:Value.at("Transfers"))if(row.at("CcgId")==credential&&row.at("CcgEpoch")==epoch&&row.at("OwnerSid")==owner&&row.at("Stage")!="Complete")
        {if(!result.empty())result+='\n';result+="Credential resume for "+row.at("ContainerId").get<std::string>()+": "+row.at("Stage").get<std::string>()+". Desired credential is retained; plain fallback is blocked.";}return result;
    }
};
}
