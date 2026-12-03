// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerConfiguration.h"
#include "HcsLayerStore.h"

namespace NanaBox::HcsContainers
{
// Serialized with layers/disks by HcsLayers::Store's protected, exclusive lock.
// Pending/Uncertain operations never release resources or silently retry.
class Catalog
{
    Json Value;
public:
    explicit Catalog(Json value={{"Version",1},{"Revision",0},{"Containers",Json::array()}}):Value(std::move(value))
    {Validate(Value);}
    static void Validate(Json const& value)
    {
        Fields(value,{"Version","Revision","Containers"});
        if(value.at("Version")!=1||!value.at("Containers").is_array()||value.at("Containers").size()>4096)
            throw winrt::hresult_invalid_argument();
        (void)HcsLayers::Unsigned(value.at("Revision"));std::set<std::string> ids,kernels;
        for(auto const& item:value.at("Containers"))
        {
            Fields(item,{"Id","OwnerSid","Epoch","KernelId","RuntimeId","Phase","Configuration","Journal"});
            if(!ids.emplace(Id(item.at("Id"))).second||!kernels.emplace(Id(item.at("KernelId"))).second)
                throw winrt::hresult_invalid_argument();
            (void)Id(item.at("Epoch"));
            if(item.at("RuntimeId")!="") (void)Id(item.at("RuntimeId"));
            auto sid=item.at("OwnerSid").get<std::string>();PSID raw=nullptr;
            winrt::check_bool(::ConvertStringSidToSidW(winrt::to_hstring(sid).c_str(),&raw));::LocalFree(raw);
            auto phase=item.at("Phase").get<std::string>();
            if(phase!="Registered"&&phase!="Created"&&phase!="Running"&&phase!="Stopped"&&phase!="Deleted"&&phase!="Pending"&&phase!="Uncertain")
                throw winrt::hresult_invalid_argument();
            (void)HcsContainerConfiguration::Parse(item.at("Configuration"));
            if(!item.at("Journal").is_array()||item.at("Journal").size()>256)throw winrt::hresult_invalid_argument();
            for(auto const& entry:item.at("Journal"))
            {
                Fields(entry,{"OperationId","Action","Epoch","Phase","HResult"});
                (void)Id(entry.at("OperationId"));(void)Id(entry.at("Epoch"));
                auto action=entry.at("Action").get<std::string>();
                if(action!="Register"&&action!="Configure"&&action!="Create"&&action!="Start"&&action!="Stop"&&action!="Terminate"&&action!="Delete"&&action!="Recover"&&action!="Process"&&action!="Rebind")
                    throw winrt::hresult_invalid_argument();
                auto state=entry.at("Phase").get<std::string>();
                if(state!="Pending"&&state!="Uncertain"&&state!="Complete")throw winrt::hresult_invalid_argument();
                if(HcsLayers::Unsigned(entry.at("HResult"))>UINT32_MAX)throw winrt::hresult_invalid_argument();
            }
        }
    }
    static Catalog Read(HcsLayers::Store& store)
    {
        auto path=store.RootPath()/L"containers.json";
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {
            auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return Catalog();
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        return Catalog(Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024)));
    }
    void Publish(HcsLayers::Store& store)
    {
        Validate(Value);store.WriteMetadata(store.RootPath()/L"containers.json",Value);
        if(Read(store).Value!=Value)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    std::uint64_t Revision()const{return HcsLayers::Unsigned(Value.at("Revision"));}
    void RequireRevision(std::uint64_t expected)const
    {if(Revision()!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));}
    void Advance()
    {if(Revision()==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));Value["Revision"]=Revision()+1;}
    Json& Find(std::string const& id,std::string const& owner,std::string const& epoch)
    {
        (void)Id(id);(void)Id(epoch);
        for(auto& item:Value["Containers"])
            if(item.at("Id")==id)
            {
                if(item.at("OwnerSid")!=owner)throw winrt::hresult_access_denied();
                if(item.at("Epoch")!=epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                return item;
            }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    Json Visible(std::string const& owner)const
    {
        auto items=Json::array();for(auto const& item:Value.at("Containers"))if(item.at("OwnerSid")==owner)items.push_back(item);
        return {{"Version",1},{"Revision",Revision()},{"Containers",items}};
    }
    Json& Register(HcsContainerConfiguration const& configuration,std::string const& owner)
    {
        if(Value.at("Containers").size()>=4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_NAMES));
        Advance();Value["Containers"].push_back({{"Id",HcsNamespaceIdentity::NewKernelId()},{"OwnerSid",owner},
            {"Epoch",HcsNamespaceIdentity::NewKernelId()},{"KernelId",HcsNamespaceIdentity::NewKernelId()},
            {"RuntimeId",""},{"Phase","Registered"},{"Configuration",configuration.Describe()},{"Journal",Json::array()}});
        return Value["Containers"].back();
    }
    std::string Begin(Json& item,std::string const& action)
    {
        if(item.at("Journal").size()>=256)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL),L"The retained container journal is full.");
        auto nonce=HcsNamespaceIdentity::NewKernelId();Advance();
        item["Journal"].push_back({{"OperationId",nonce},{"Action",action},{"Epoch",item.at("Epoch")},{"Phase","Pending"},{"HResult",0}});
        item["Phase"]="Pending";return nonce;
    }
    void Complete(Json& item,std::string const& nonce,HRESULT status,std::string const& phase)
    {
        if(item.at("Journal").empty()||item.at("Journal").back().at("OperationId")!=nonce)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Advance();auto& entry=item["Journal"].back();entry["HResult"]=static_cast<std::uint32_t>(status);
        entry["Phase"]=FAILED(status)?"Uncertain":"Complete";item["Phase"]=FAILED(status)?"Uncertain":phase;
    }
};
}
