// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestPackageFetch.h"
#include "GuestPackageSsh.h"
#include "GuestToolMedia.h"
#include "GuestSetupPlan.h"
#include "GuestMaintenanceDispatch.h"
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
    Json UnconfirmedInstance=nullptr, ReceiptInstance=nullptr;
    std::string Id, ReceiptId, ReceiptOperation;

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
        bool quick = action == "QuickInstall";
        bool ssh=action=="InstallSsh"||action=="InstallSshArm";
        if (!quick && !ssh && action != "Query" && action != "Install" && action != "Eject" &&
            action != "Upgrade" && action != "Uninstall") throw winrt::hresult_invalid_argument();
        if (!UnconfirmedInstance.is_null() && action != "Query")
            throw winrt::hresult_error(E_PENDING,L"Verify the previous maintenance request inside the guest before reopening these controls.");
        if (!ReceiptInstance.is_null() && action != "Query")
            throw winrt::hresult_error(E_PENDING,L"Check the acknowledged maintenance result before continuing.");
        if (action != "Upgrade" && action != "Uninstall") Expected = nullptr;
        if (GuestSetupMediaOnly(platform) && !ssh)
        {
            // An explicit ARM64 selection never probes or writes legacy VSOCK maintenance.
            if (quick) { quick = false; action = "Install"; }
            if (action != "Install" && action != "Eject")
                throw winrt::hresult_invalid_argument(
                    L"Windows ARM64 supports installer media only; perform maintenance inside the guest.");
        }
        auto target=platform;
        if(ssh)platform=action=="InstallSshArm"?"linux-arm64":"linux-amd64";
        auto current=Resolve();
        if (!UnconfirmedInstance.is_null() && UnconfirmedInstance != current)
            throw winrt::hresult_error(E_CHANGED_STATE,L"The original runtime changed. This guest cannot verify the previous maintenance request.");
        if (!ReceiptInstance.is_null() && ReceiptInstance != current)
            throw winrt::hresult_error(E_CHANGED_STATE,L"The original runtime changed. This guest cannot verify the maintenance receipt.");
        auto runtime=winrt::guid(winrt::to_hstring(current.at("RuntimeId").get<std::string>()));
        if (quick || action == "Query")
        {
            Json info;
            bool refused = false;
            try { info = ManageGuestPackage(runtime,"Query",platform,{}); }
            catch (winrt::hresult_error const& error)
            {
                // Only a refused initial connection offers the bootstrap path.
                // Timeouts, access errors and malformed replies stay failures.
                if (!quick || (error.code() != HRESULT_FROM_WIN32(WSAECONNREFUSED) &&
                    error.code() != HRESULT_FROM_WIN32(ERROR_CONNECTION_REFUSED))) throw;
                refused = true;
            }
            auto plan = PlanGuestSetup(platform, refused ? nullptr : &info);
            platform = plan.Platform;
            if (current != Resolve()) throw winrt::hresult_error(E_CHANGED_STATE);
            if (plan.Action == GuestSetupAction::Upgrade) Expected = current;
            if (!quick)
            {
                if (!ReceiptInstance.is_null())
                {
                    auto state = GuestMaintenanceReceiptState::Unknown;
                    try
                    {
                        auto receipt = ReadGuestPackageReceipt(runtime, ReceiptId, ReceiptOperation);
                        state = MatchGuestMaintenanceReceipt(ReceiptId, ReceiptOperation,
                            receipt.at("ReceiptId").get<std::string>(),
                            receipt.at("Operation").get<std::string>(),
                            receipt.at("Result").get<std::string>());
                    }
                    catch (winrt::hresult_error const&) {}
                    catch (std::exception const&) {}
                    if (current != Resolve()) throw winrt::hresult_error(E_CHANGED_STATE);
                    info["MaintenanceReceiptState"] = state == GuestMaintenanceReceiptState::Success
                        ? "Success" : state == GuestMaintenanceReceiptState::Failed ? "Failed" : "Unknown";
                    if (state != GuestMaintenanceReceiptState::Unknown)
                    {
                        ReceiptInstance = nullptr;
                        ReceiptId.clear();
                        ReceiptOperation.clear();
                    }
                }
                info["CanManage"] = UnconfirmedInstance.is_null() && ReceiptInstance.is_null() &&
                    plan.Action == GuestSetupAction::Upgrade;
                info["MaintenanceUnconfirmed"] = !UnconfirmedInstance.is_null();
                return info;
            }
            if (plan.Action == GuestSetupAction::Pending)
            {
                auto pending = message("Maintenance is already in progress. Check the version again later.",
                    L"已有维护任务正在运行，请稍后查询版本。");
                pending["MaintenancePending"] = true;
                return pending;
            }
            action = plan.Action == GuestSetupAction::Upgrade ? "Upgrade" : "Install";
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
        std::string verifiedMedia;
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
            archive=FetchGuestPackage(platform,action=="Install"?&verifiedMedia:nullptr);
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
            bool launcher = CreateGuestToolMedia(archive,iso,verifiedMedia);
            if (current != Resolve()) throw winrt::hresult_error(E_CHANGED_STATE);
            auto stage=archive.parent_path().filename().wstring().substr(8);
            std::filesystem::remove(archive);
            Json mount={{"Action","Mount"},{"Stage",winrt::to_string(stage)}};
            // After dispatch, even a lost reply may mean the DVD is in use.
            // Let the runtime release it at eject/stop, never delete on timeout.
            iso.clear();
            media(mount);
            if (GuestSetupMediaOnly(platform))
                return message("ARM64 DVD mounted. Open HCSBoxGuestToolSetup.exe inside the Windows ARM64 guest. Remote maintenance was not used.",
                    L"ARM64 安装光盘已挂载。请在 Windows ARM64 客体中打开 HCSBoxGuestToolSetup.exe。未使用远程维护。");
            if (platform == "windows-x64")
            {
                if (launcher)
                    return message("DVD mounted. Open HCSBoxGuestToolSetup.exe in the guest for a new install. An update-capable launcher can also update an eligible default installation. If the launcher declines, use install.cmd with PowerShell 7 x64.",
                        L"安装光盘已挂载。首次安装请在客体中打开 HCSBoxGuestToolSetup.exe。支持更新的新版安装器也能更新符合条件的默认安装；若安装器拒绝，请使用 install.cmd（需 PowerShell 7 x64）。");
                return message("DVD mounted. Run install.cmd in the guest to install or preserve existing settings. PowerShell 7 x64 is required.",
                    L"安装光盘已挂载。请在客体中运行 install.cmd 安装或保留现有设置，需要 PowerShell 7 x64。");
            }
            return message("DVD mounted. In the guest, open Install HCSBox Guest Tool if your desktop allows it. Otherwise run sudo sh install.sh from the DVD.",
                L"安装光盘已挂载。请在客体中打开“安装 HCSBox 客体工具”。如果桌面不允许运行，请在光盘目录执行 sudo sh install.sh。");
        }
        if (action!="Upgrade" && action!="Uninstall") throw winrt::hresult_invalid_argument();
        // From this point a failure is not proof that the guest did not accept.
        // A later generic version/status query cannot identify this submission.
        UnconfirmedInstance = current;
        std::string receiptId;
        if (!GuestMaintenanceAccepted(
            [&]
            {
                auto reply = ManageGuestPackage(runtime, action, platform, archive.wstring());
                if (!reply.value("Accepted", false)) return false;
                if (!reply.contains("ReceiptId")) return true; // Older installed agent.
                receiptId = reply.at("ReceiptId").get<std::string>();
                return GuestMaintenanceReceiptIdValid(receiptId);
            },
            [&] { return current == Resolve(); }))
        {
            auto unknown=message("Maintenance outcome is unknown. Verify inside the original guest before reopening these controls or retrying. A version check is read-only and cannot prove the request completed.",
                L"维护结果未知。请先在原客体内确认，再重新打开此处或重试。查询版本是只读操作，不能证明请求已完成。");
            unknown["MaintenanceUnconfirmed"]=true;
            return unknown;
        }
        if (!receiptId.empty())
        {
            ReceiptId = std::move(receiptId);
            ReceiptOperation = action;
            ReceiptInstance = current;
        }
        UnconfirmedInstance=nullptr;
        auto accepted = action == "Uninstall"
            ? message("Removal request accepted. Verify removal inside the guest; a lost connection is not proof.",
                L"卸载请求已受理。请在客体中确认卸载结果，连接中断不代表卸载成功。")
            : message("Update request accepted. After the service restarts, choose Check version to verify the result.",
                L"升级请求已受理。服务重启后，请点“查询版本”核实结果。");
        accepted["MaintenanceAccepted"] = true;
        accepted["MaintenanceReceiptPending"] = !ReceiptInstance.is_null();
        return accepted;
    }
};
}
