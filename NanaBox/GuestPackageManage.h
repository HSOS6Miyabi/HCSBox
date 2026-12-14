// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestPackageFetch.h"
#include "GuestPackageSsh.h"
#include "GuestToolMedia.h"
#include "GuestPackageView.h"
#include "GuestIPv4View.h"

namespace NanaBox
{
struct GuestPackageBinding
{
    using Json=nlohmann::json;
    std::wstring Path;
    std::function<Json(Json const&)> Local,Service=ExecuteRuntimeServiceAction;
    std::mutex Gate;
    Json Expected=nullptr;
    std::string Id;

    Json Resolve()
    {
        if(Local)return Local({{"OwnerWork","GuestToolIdentity"}});
        auto catalog=Service({{"Action","List"}});
        std::string selected;
        for(auto const& item:catalog.at("Machines"))
        {
            auto path=::GetAbsolutePath(winrt::to_hstring(item.at("SourcePath").get<std::string>()).c_str());
            if(::_wcsicmp(path.c_str(),Path.c_str()))continue;
            if(!selected.empty())throw winrt::hresult_error(E_INVALIDARG,L"Ambiguous registration.");
            selected=CanonicalNativeCheckpointId(item.at("Id").get<std::string>());
        }
        if(selected.empty()||(!Id.empty()&&selected!=Id))
            throw winrt::hresult_error(E_FAIL,L"Open the running VM console or refresh registration.");
        Id=selected;
        return Service({{"Action","GuestRuntimeStatus"},{"Id",Id}}).at("Instance");
    }
    Json Run(std::string action,std::string platform)
    {
        std::lock_guard lock(Gate);
        bool zh=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        auto message=[&](char const* en,wchar_t const* cn){return Json{{"Message",zh?winrt::to_string(std::wstring_view(cn)):std::string(en)}};};
        bool ssh=action=="InstallSsh"||action=="InstallSshArm";
        auto target=platform;
        if(ssh)platform=action=="InstallSshArm"?"linux-arm64":"linux-amd64";
        auto current=Resolve();
        auto runtime=winrt::guid(winrt::to_hstring(current.at("RuntimeId").get<std::string>()));
        if(action=="Query")
        {
            Expected=nullptr;
            auto info=ManageGuestPackage(runtime,action,platform,{});
            Expected=current;
            auto result=info.value("LastResult","");
            if(!result.empty())
            {
                auto displayResult=zh?winrt::to_string(std::wstring_view(
                    result=="Success"?L"上次维护成功":result=="Pending"?L"维护进行中":L"上次维护失败")):result;
                info["Version"]=info.at("Version").get<std::string>()+" \xC2\xB7 "+displayResult;
            }
            return info;
        }
        if(action=="Upgrade"||action=="Uninstall")
        {
            if(Expected!=current)throw winrt::hresult_error(E_CHANGED_STATE,L"Query this guest again.");
            Expected=nullptr;
        }
        auto media=[&](Json const& request)
        {
            Json result=Local?Local({{"OwnerWork","GuestToolMedia"},{"RuntimeId",current.at("RuntimeId")},{"Request",request}}):
                Service({{"Action","GuestToolMedia"},{"Id",Id},{"ExpectedInstance",current},{"Request",request}});
            if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"Guest media operation failed.");
        };
        if(action=="Eject"){media({{"Action","Eject"}});return message("Installer ejected.",L"安装盘已弹出。");}
        std::filesystem::path archive,iso;
        auto cleanup=Mile::ScopeExitTaskHandler([&](){
            std::error_code ec;
            if(!archive.empty())
            {
                std::filesystem::remove(archive,ec);
                if(!iso.empty())std::filesystem::remove(iso,ec);
                std::filesystem::remove(archive.parent_path(),ec);
            }
        });
        if(action!="Uninstall")
        {
            archive=FetchGuestPackage(platform);
            if(current!=Resolve())throw winrt::hresult_error(E_CHANGED_STATE);
        }
        if(ssh)
        {
            InstallGuestPackageSsh(archive,target);
            return message("SSH installer exited successfully. Check the version.",L"SSH 安装程序已成功退出，请查询版本。");
        }
        if(action=="Install")
        {
            iso=archive.parent_path()/L"GuestTools.iso";
            CreateGuestToolMedia(archive,iso);
            auto stage=archive.parent_path().filename().wstring().substr(8);
            std::filesystem::remove(archive);
            media({{"Action","Mount"},{"Stage",winrt::to_string(stage)}});
            iso.clear();
            return platform=="windows-x64"?message("Run install.cmd on the DVD.",L"请运行光盘中的 install.cmd。"):
                message("Run sudo sh install.sh on the DVD.",L"请在光盘目录运行 sudo sh install.sh。");
        }
        auto result=ManageGuestPackage(runtime,action,platform,archive.wstring());
        if(!result.value("Accepted",false))throw winrt::hresult_error(E_FAIL);
        return message("Guest accepted the request. Check the service after maintenance.",
            L"客体已接受维护请求。请稍后查询版本或检查服务状态。");
    }
};
}
