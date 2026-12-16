// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestPackageFetch.h"
#include "GuestPackageSsh.h"
#include "GuestToolMedia.h"
#include "GuestSetupPlan.h"
#include "GuestMaintenanceDispatch.h"
#include "GuestMediaReview.h"
#include "GuestNativeSetupReview.h"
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
    Json MediaInstance=nullptr;
    std::string MediaStage;
    GuestMediaReview::InstallerRoute MediaRoute = GuestMediaReview::InstallerRoute::Unknown;
    GuestMediaReview::Operation PendingMedia = GuestMediaReview::Operation::None;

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
        if (action=="InspectNativeSetup")
        {
            using GuestNativeSetupReview::Outcome;
            if (platform!="windows-x64") throw winrt::hresult_invalid_argument();
            auto const original=Resolve();
            auto const id=winrt::guid(winrt::to_hstring(original.at("RuntimeId").get<std::string>()));
            auto current=[&]() { try { return original==Resolve(); } catch (...) { return false; } };
            auto result=ReadNativeGuestSetupStatus(id,current);
            if (!current()) result=Outcome::RuntimeChanged;
            switch(result)
            {
            case Outcome::RuntimeChanged:
                return message("The selected runtime changed or became unavailable. No earlier installer result is shown.",
                    L"所选运行实例已更换或不可访问。不显示先前实例的安装器检查结果。");
            case Outcome::UnsupportedPlatform:
                return message("The responding guest is not Windows x64. No native setup status request was sent.",
                    L"响应客体不是 Windows x64。未发送原生安装状态请求。");
            case Outcome::NotAdvertised:
                return message("The Windows x64 guest responded but does not advertise this check. Older Guest Tool versions do not support it.",
                    L"Windows x64 客体已响应，但未声明支持此检查。旧版客体工具不支持此功能。");
            case Outcome::Unavailable:
                return message("The guest answered, but could not inspect the service configuration. No update was started.",
                    L"客体已响应，但无法检查服务配置。未启动更新。");
            case Outcome::NotInstalled:
                return message("Neither Guest Tool service is registered. Check inside the guest before a fresh DVD installation.",
                    L"两个客体工具服务均未注册。请先在客体内核实，再从光盘全新安装。");
            case Outcome::Partial:
                return message("Only one Guest Tool service is registered. Inspect the partial installation inside the guest.",
                    L"只注册了一个客体工具服务。请在客体内检查不完整的安装。");
            case Outcome::Customized:
                return message("The services have nondefault settings. Review them inside the guest before using the DVD installer.",
                    L"服务配置不是默认配置。使用光盘安装器前，请在客体内检查这些设置。");
            case Outcome::Disabled:
                return message("At least one Guest Tool service is disabled. Review its startup setting inside the guest.",
                    L"至少一个客体工具服务已禁用。请在客体内检查其启动设置。");
            case Outcome::Unsettled:
                return message("At least one Guest Tool service is changing state. Check again after it settles.",
                    L"至少一个客体工具服务正在切换状态。请等状态稳定后再查。");
            case Outcome::DefaultServiceAclRestricted:
                return message("Both service registrations match the default, and their observed ACLs restrict service configuration changes. Installed files, payload and update eligibility were not verified.",
                    L"两个服务均符合默认注册配置，观测到的服务 ACL 限制了配置更改。未核实安装文件、更新包或更新资格。");
            case Outcome::DefaultServiceAclNonDefault:
                return message("Both registrations look default, but at least one service has a nondefault owner or permits another account to change its configuration. Inspect inside the guest.",
                    L"两个服务的注册配置符合默认值，但至少一个服务的所有者不是默认帐户，或允许其他帐户更改配置。请在客体内检查。");
            case Outcome::DefaultServiceAclUnverified:
                return message("Both registrations look default, but service ownership or configuration permissions could not be verified. No update was started.",
                    L"两个服务的注册配置符合默认值，但无法核实服务所有者或配置权限。未启动更新。");
            case Outcome::DefaultRegistrationShape:
                return message("Both services have the default registration shape. File ownership and installer eligibility were not verified. No update was started.",
                    L"两个服务均符合默认注册配置。文件所有权和安装资格尚未核实，未启动更新。");
            case Outcome::StatusNotVerified:
                return message("The guest advertised the check, but no valid installer status was received. No update was started.",
                    L"客体声明支持检查，但未收到有效的安装状态。未启动更新。");
            default:
                return message("Could not read the guest's identity. Setup support is unknown.",
                    L"未能读取客体身份，无法判断是否支持安装检查。");
            }
        }
        bool const inspectMedia = action == "InspectMedia";
        bool quick = action == "QuickInstall";
        bool ssh=action=="InstallSsh"||action=="InstallSshArm";
        if (!quick && !ssh && !inspectMedia && action != "Query" && action != "Install" && action != "Eject" &&
            action != "Upgrade" && action != "Uninstall") throw winrt::hresult_invalid_argument();
        if (!UnconfirmedInstance.is_null() && action != "Query" && !inspectMedia)
            throw winrt::hresult_error(E_PENDING,L"Verify the previous maintenance request inside the guest before reopening these controls.");
        if (!ReceiptInstance.is_null() && action != "Query" && !inspectMedia)
            throw winrt::hresult_error(E_PENDING,L"Check the acknowledged maintenance result before continuing.");
        if (PendingMedia != GuestMediaReview::Operation::None && !inspectMedia && action != "Query")
            throw winrt::hresult_error(E_PENDING,L"Check the previous installer DVD request first. It will not be retried automatically.");
        if (!inspectMedia && action != "Upgrade" && action != "Uninstall") Expected = nullptr;
        if (GuestSetupMediaOnly(platform) && !ssh && !inspectMedia)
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
        if (!inspectMedia && !UnconfirmedInstance.is_null() && UnconfirmedInstance != current)
            throw winrt::hresult_error(E_CHANGED_STATE,L"The original runtime changed. This guest cannot verify the previous maintenance request.");
        if (!inspectMedia && !ReceiptInstance.is_null() && ReceiptInstance != current)
            throw winrt::hresult_error(E_CHANGED_STATE,L"The original runtime changed. This guest cannot verify the maintenance receipt.");
        auto runtime=winrt::guid(winrt::to_hstring(current.at("RuntimeId").get<std::string>()));
        auto media=[&](Json const& request)
        {
            Json result=Local?Local({{"OwnerWork","GuestToolMedia"},{"RuntimeId",current.at("RuntimeId")},{"Request",request}}):
                Service({{"Action","GuestToolMedia"},{"Id",Id},{"ExpectedInstance",current},{"Request",request}});
            if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"Guest media operation failed.");
            return result;
        };
        auto mediaUnknown=[&]()
        {
            auto reply=message("Installer DVD outcome is unconfirmed. Check the original guest. Do not repeat the mount or eject, and do not delete the staged image. After the original runtime is fully stopped, its owner can release known media.",
                L"安装光盘结果未确认。请检查原客体，不要重复挂载或弹出，也不要删除暂存映像。原运行实例完全停止后，所有者可释放已记录的介质。");
            reply["MediaUnconfirmed"]=true;
            return reply;
        };
        auto clearMedia=[&]()
        {
            PendingMedia=GuestMediaReview::Operation::None;
            MediaStage.clear();
            MediaRoute=GuestMediaReview::InstallerRoute::Unknown;
            MediaInstance=nullptr;
        };
        auto continueMedia=[&]()
        {
            using GuestMediaReview::InstallerRoute;
            switch (MediaRoute)
            {
            case InstallerRoute::WindowsArm64Native:
                return message("The owner acknowledged this DVD. Check that it appears in the Windows ARM64 guest, then open HCSBoxGuestToolSetup.exe on it.",
                    L"所有者已确认此光盘。请在 Windows ARM64 客体中确认光盘可见，再打开其中的 HCSBoxGuestToolSetup.exe。");
            case InstallerRoute::WindowsX64Native:
                return message("The owner acknowledged this DVD. Check that it appears in the Windows guest, then open HCSBoxGuestToolSetup.exe on it. If the launcher declines, use the DVD README for manual setup.",
                    L"所有者已确认此光盘。请在 Windows 客体中确认光盘可见，再打开其中的 HCSBoxGuestToolSetup.exe；若安装器拒绝，请按光盘 README 手动安装。");
            case InstallerRoute::WindowsX64Script:
                return message("The owner acknowledged this DVD. Check that it appears in the guest, then run install.cmd from it with PowerShell 7 x64 installed.",
                    L"所有者已确认此光盘。请在客体中确认光盘可见并安装 PowerShell 7 x64，再运行光盘中的 install.cmd。");
            case InstallerRoute::Linux:
                return message("The owner acknowledged this DVD. Check that it appears in the Linux guest, then open Install HCSBox Guest Tool. If the desktop blocks it, run sudo sh install.sh from the DVD.",
                    L"所有者已确认此光盘。请在 Linux 客体中确认光盘可见，再打开“安装 HCSBox 客体工具”；若桌面阻止运行，请在光盘目录执行 sudo sh install.sh。");
            default:
                return message("The owner acknowledged a DVD. The guest must verify it is visible. Consult its README.",
                    L"所有者已确认光盘。请在客体中核实光盘可见，并查看其 README。");
            }
        };
        if (inspectMedia)
        {
            if (PendingMedia != GuestMediaReview::Operation::None && MediaInstance != current)
                return mediaUnknown(); // Do not ask a replacement runtime about the prior request.
            try
            {
                Json request={{"Action","Inspect"}};
                auto const canIdentify = PendingMedia!=GuestMediaReview::Operation::Eject &&
                    MediaInstance==current && !MediaStage.empty();
                if (canIdentify) request["Stage"]=MediaStage;
                auto const reply=media(request);
                auto const sameRuntime=winrt::guid(winrt::to_hstring(reply.at("RuntimeId").get<std::string>()))==runtime
                    && current==Resolve();
                auto const record=reply.at("OwnerRecord").get<bool>();
                auto const exact=reply.at("ExactStageAcknowledged").get<bool>();
                if (!sameRuntime || reply.at("NativeAttachmentVerified").get<bool>() || (exact && !record))
                    throw winrt::hresult_error(E_CHANGED_STATE);
                if (canIdentify && GuestMediaReview::CanResolve(PendingMedia,sameRuntime,record,exact))
                    PendingMedia=GuestMediaReview::Operation::None;
                if (PendingMedia != GuestMediaReview::Operation::None) return mediaUnknown();
                if (GuestMediaReview::MayOfferContinuation(MediaRoute,PendingMedia,canIdentify && sameRuntime,record,exact))
                {
                    auto status=continueMedia();
                    status["MediaUnconfirmed"]=false;
                    return status;
                }
                clearMedia(); // Local review metadata only; never release or delete the image here.
                auto status=record ?
                    message("The owner recorded an installer DVD. The native slot and guest visibility are unverified. Check the original guest; you can explicitly eject the recorded DVD when finished.",
                        L"所有者记录了安装光盘，但未核实原生插槽和客体可见性。请在原客体中检查；使用完毕后可手动弹出已记录的光盘。") :
                    message("The owner has no recorded installer DVD. This is not proof the native slot is empty.",
                        L"所有者没有安装光盘记录。这不能证明原生插槽为空。");
                status["MediaUnconfirmed"]=false;
                return status;
            }
            catch (...)
            {
                if (PendingMedia != GuestMediaReview::Operation::None) return mediaUnknown();
                throw;
            }
        }
        if (action=="Eject")
        {
            MediaInstance=current;
            PendingMedia=GuestMediaReview::Operation::Eject;
            try
            {
                media({{"Action","Eject"}});
                if (current!=Resolve()) return mediaUnknown();
            }
            catch (...) { return mediaUnknown(); }
            clearMedia();
            return message("The owner acknowledged the eject request. Guest visibility is not independently verified.",
                L"所有者已确认弹出请求，未独立核实客体可见性。");
        }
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
            MediaInstance=current;
            MediaStage=mount.at("Stage").get<std::string>();
            MediaRoute=GuestMediaReview::RouteFromMedia(platform,launcher);
            PendingMedia=GuestMediaReview::Operation::Mount;
            iso.clear();
            try
            {
                media(mount);
                if (current!=Resolve()) return mediaUnknown();
            }
            catch (...) { return mediaUnknown(); }
            PendingMedia=GuestMediaReview::Operation::None;
            return continueMedia();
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
