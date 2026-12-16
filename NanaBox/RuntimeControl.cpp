#include "pch.h"
#include <chrono>
#include "RuntimeBuildIdentity.h"
#include "RuntimeControl.h"
#include "RuntimeService.h"
#include "DelegatedColdStartStorage.h"
#include "RuntimeErrorDetail.h"
#include "RuntimeControlProtocol.h"
#include "VirtualMachineRuntime.h"
#include "SerialConsoleBroker.h"
#include "SerialRelayPowerPolicy.h"
#include "NativeScsiInventory.h"
#include "Utils.h"
#include "NetworkPortSettings.h"
#include "MirroredNetworking.h"
#include <Mile.Helpers.h>
#include <ShlObj.h>
#include <sddl.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>
#pragma comment(lib, "advapi32.lib")

namespace
{
    using namespace NanaBox::RuntimeControlDetail;
    Json ErrorResponse()
    {
        auto Response = NanaBox::RuntimeErrors::CurrentResponse();
        Response["Version"] = 1;
        return Response;
    }

    // Public labels only: the startup progress callback must never pass
    // configuration paths, credentials or other request data as stage text.
    template<class Start>
    void WithNativeStartupDiagnostics(Start&& start)
    {
        std::string stage = "Preparing native startup";
        try
        {
            start([&](char const* value)
            {
                auto label = NanaBox::RuntimeErrors::Label(Json(value));
                if (!label.empty()) stage = std::move(label);
                std::fprintf(stderr, "Runtime startup: %s\n", stage.c_str());
                std::fflush(stderr);
            });
        }
        catch (...) { NanaBox::RuntimeErrors::Rethrow("Start", stage.c_str()); }
    }

    std::string NativeWorkerFailureMessage(Json const& response)
    {
        auto message = response.value("Message", std::string("Runtime operation failed."));
        auto stage = NanaBox::RuntimeErrors::Label(response.value("Stage", Json{}));
        return stage.empty() ? message : "Startup stage: " + stage + "\n" + message;
    }

    struct ExitNotification
    {
        winrt::handle Event = MakeEvent();
        std::atomic<UINT_PTR> Generation{0};
    };

    // The owner serializes every runtime operation and exit cleanup on one
    // thread. HCS callbacks only publish notifications; they never touch state.
    void Serve(std::wstring const& PipeName, HANDLE Exited, std::function<bool()> const& ObserveExit,
        std::function<Json(Json const&)> const& Dispatch, std::wstring const& Security,
        std::function<void()> const& Ready = {},bool PollExit = false)
    {
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            Security.c_str(), SDDL_REVISION_1, &Descriptor, nullptr));
        auto FreeDescriptor = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Descriptor); });
        SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), Descriptor, FALSE};
        winrt::handle Pipe(::CreateNamedPipeW(PipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, MaximumMessage, MaximumMessage, 0, &Attributes));
        if (Pipe.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        auto ConnectedEvent = MakeEvent();
        if (Ready) Ready();
        for (;;)
        {
            // A stopped owner may retain a bounded crash-report grace period.
            // Reevaluate it even if no further native notification arrives.
            if ((PollExit||::WaitForSingleObject(Exited,0)==WAIT_OBJECT_0)&&ObserveExit()) return;
            ::ResetEvent(ConnectedEvent.get());
            OVERLAPPED Connect{};
            Connect.hEvent = ConnectedEvent.get();
            BOOL Connected = ::ConnectNamedPipe(Pipe.get(), &Connect);
            auto Error = Connected ? ERROR_SUCCESS : ::GetLastError();
            if (Error == ERROR_IO_PENDING)
            {
                HANDLE Events[]{Exited, ConnectedEvent.get()};
                auto Wait = ::WaitForMultipleObjects(2, Events, FALSE, PollExit?1000:INFINITE);
                if (Wait != WAIT_OBJECT_0 + 1)
                {
                    auto WaitError = ::GetLastError();
                    ::CancelIoEx(Pipe.get(), &Connect);
                    DWORD Ignored = 0;
                    ::GetOverlappedResult(Pipe.get(), &Connect, &Ignored, TRUE);
                    ::DisconnectNamedPipe(Pipe.get());
                    if (Wait != WAIT_OBJECT_0 && Wait != WAIT_TIMEOUT) winrt::throw_hresult(HRESULT_FROM_WIN32(WaitError));
                    if (ObserveExit()) return;
                    continue;
                }
                DWORD Ignored = 0;
                if (!::GetOverlappedResult(Pipe.get(), &Connect, &Ignored, FALSE))
                {
                    Error = ::GetLastError();
                    ::DisconnectNamedPipe(Pipe.get());
                    if (Error == ERROR_NO_DATA || Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED) continue;
                    winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                }
            }
            else if (Error != ERROR_SUCCESS && Error != ERROR_PIPE_CONNECTED)
            {
                ::DisconnectNamedPipe(Pipe.get());
                if (Error == ERROR_NO_DATA || Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED) continue;
                winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            }
            try
            {
                Json Response;
                try
                {
                    auto Request = ReadMessage(Pipe.get(), ::GetTickCount64() + 5000);
                    ValidateRequest(Request);
                    try { Response = Dispatch(Request); }
                    catch (...) { NanaBox::RuntimeErrors::Rethrow(Request.at("Command").get<std::string>().c_str(), "dispatch"); }
                    Response["Version"] = 1;
                    if(!Response.contains("Success"))Response["Success"] = true;
                }
                catch (...) { Response = ErrorResponse(); }
                WriteMessage(Pipe.get(), Response, ::GetTickCount64() + 5000);
            }
            catch (...) { /* A disconnected or stalled client cannot stop its VM. */ }
            // DisconnectNamedPipe discards unread buffers. Ensure the client
            // consumed the framed response without an unbounded flush wait:
            // it acknowledges receipt with one byte within five seconds.
            try
            {
                unsigned char Acknowledged = 0;
                Transfer(Pipe.get(), &Acknowledged, 1, false, ::GetTickCount64() + 5000);
            }
            catch (...) {}
            ::DisconnectNamedPipe(Pipe.get());
        }
    }


}

int NanaBox::RunRuntimeWorker(std::wstring const& ConfigurationPath, std::wstring const& WorkingDirectory, std::wstring const& ReadyEvent, std::wstring const& SerialDesktopSid, std::wstring const& DelegatedTicket) noexcept
{
    try
    {
        if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
        // The production gate rejects every delegated ticket today. Do not
        // emit the dormant worker path until host-input admission is ready.
        constexpr bool EnableDelegatedColdStartWorkerWiring = false;
        std::optional<DelegatedColdStart::StoragePin> delegatedRoot, delegatedConfig, delegatedDirectory, delegatedImage;
        if (!DelegatedTicket.empty())
        {
            RequireDelegatedColdStartHostInputsVerified();
            if constexpr (EnableDelegatedColdStartWorkerWiring)
            {
                auto selectedConfig = std::filesystem::path(ConfigurationPath);
                delegatedConfig.emplace(selectedConfig, false);
                delegatedRoot.emplace(selectedConfig.parent_path(), true);
                delegatedDirectory.emplace(std::filesystem::path(WorkingDirectory), true);
                delegatedImage.emplace(std::filesystem::path(::GetCurrentProcessModulePath()), false);
            }
        }
        auto AbsolutePath = ::GetAbsolutePath(ConfigurationPath);
        auto PipeName = RuntimeControlPipe(AbsolutePath);
        auto Directory = WorkingDirectory.empty() ? std::filesystem::path(AbsolutePath).parent_path().wstring() : ::GetAbsolutePath(WorkingDirectory);
        winrt::handle Ready;
        if (!ReadyEvent.empty())
        {
            if (ReadyEvent.rfind(L"Global\\NanaBox.Runtime.Ready.", 0) != 0) throw winrt::hresult_invalid_argument(L"Invalid runtime readiness event.");
            Ready.attach(::OpenEventW(EVENT_MODIFY_STATE, FALSE, ReadyEvent.c_str()));
            winrt::check_pointer(Ready.get());
        }
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
        winrt::check_bool(::SetCurrentDirectoryW(Directory.c_str()));
        auto Notification = std::make_shared<ExitNotification>();
        VirtualMachineRuntime Runtime(AbsolutePath);
        SerialConsoleBroker serial[2];
        std::string serialUpstream[2];
        ULONGLONG serialRetry[2]{};
        auto SyncSerial = [&]() noexcept
        {
            if (Runtime.Configuration().WcowUtilityVm.Configured) return;
            auto const& ports = Runtime.Configuration().ComPorts;
            for (unsigned index = 0; index < 2; ++index)
            {
                auto const& upstream = index ? ports.ComPort2 : ports.ComPort1;
                try
                {
                    auto& relay = serial[index];
                    auto const powerTransition = Runtime.IsPowerTransitionPending();
                    auto const isRunning = Runtime.IsRunning();
                    auto const running = isRunning && !powerTransition;
                    relay.Pause(SerialRelayPowerPolicy::ShouldSuspend(true, isRunning, Runtime.IsPaused(), powerTransition));
                    // Keep attached clients through a restart of the same COM
                    // endpoint, including a transient absence of an auto path.
                    if (!running) continue;
                    if (upstream != serialUpstream[index])
                    {
                        relay.Stop();
                        serialUpstream[index] = upstream;
                        serialRetry[index] = 0;
                    }
                    if (!upstream.empty() && relay.ApiPath().empty() && GetTickCount64() >= serialRetry[index])
                    {
                        serialRetry[index] = GetTickCount64() + 1000;
                        relay.Start(std::wstring(winrt::to_hstring(upstream)), SerialDesktopSid);
                    }
                }
                catch (...) { std::fprintf(stderr, "Serial COM%u relay unavailable.\n", index + 1); }
            }
        };
        VirtualMachineRuntime::ColdStartAdmission verifyColdStart;
        if constexpr (EnableDelegatedColdStartWorkerWiring)
        {
            if (!DelegatedTicket.empty())
                verifyColdStart = [&](std::string const& exact, VirtualMachineConfiguration const&)
                {
                    ConsumeDelegatedColdStart(AbsolutePath, DelegatedTicket, ReadyEvent, exact);
                    // The protected root, workdir and image remain pinned. The
                    // snapshot itself must be replaceable by startup's exact-byte
                    // CAS (including automatic checkpoints). A failed consume never
                    // reaches this point or proceeds to native startup.
                    delegatedConfig.reset();
                };
        }
        auto Start = [&]()
        {
            WithNativeStartupDiagnostics([&](auto const& report)
            {
                Runtime.Start([Notification](UINT_PTR Generation)
                    { Notification->Generation.store(Generation); ::SetEvent(Notification->Event.get()); }, report, RuntimeStartReason::Normal, verifyColdStart);
                verifyColdStart = {};
            });
            SyncSerial();
            if (Ready) winrt::check_bool(::SetEvent(Ready.get()));
        };
        bool Restarting = false;
        auto ObserveExit = [&]()
        {
            ::ResetEvent(Notification->Event.get());
            if(!Runtime.IsRunning()&&(!Runtime.HasHcsMigrationTransition()||Runtime.HasCommittedMigrationTarget())&&
                !Runtime.HasRetainedWerReport())
            { return Runtime.CompleteRetainedExit(); }
            if (!Runtime.AcceptExit(Notification->Generation.exchange(0)))
            {
                SyncSerial();
                return false;
            }
            SyncSerial();
            if(Runtime.HasHcsMigrationTransition()||Runtime.HasRetainedWerReport())return false;
            if (!Restarting) return true;
            Restarting = false;
            Start();
            return false;
        };
        auto Dispatch = [&](Json const& Request)
        {
            auto Command = ValidateRequest(Request);
            auto refreshSerial = Mile::ScopeExitTaskHandler([&]() { SyncSerial(); });
            if(Runtime.Configuration().WcowUtilityVm.Configured&&Command!="Status"&&Command!="Shutdown"&&Command!="Restart"&&Command!="ForcePowerOff"&&Command!="ForceRestart")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Use the utility-VM lifecycle and hosted-container controls for this role.");
            auto Identity = Json{{"RuntimeId", Runtime.RuntimeId()}, {"ProcessId", ::GetCurrentProcessId()},
                {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", Runtime.Generation()}};
            if (Request.contains("ExpectedInstance")) RequireInstance(Request.at("ExpectedInstance"), Identity);
            if(Runtime.HasVirtualPciTransition()&&Command=="ForcePowerOff"&&!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"PCI recovery force termination requires the exact owner instance and generation.");
            if(Runtime.HasHcsTemplateTransition()&&Command!="Status"&&Command!="HcsClone"&&Command!="ForcePowerOff")
                throw winrt::hresult_error(E_PENDING,L"The source has entered a template transition. Inspect the template journal or terminate this runtime before other work.");
            if(Runtime.HasHcsMigrationTransition()&&Command!="Status"&&Command!="HcsMigration")
                throw winrt::hresult_error(E_PENDING,L"The source is restricted to migration recovery and inspection until its migration session is resolved.");
            if(!Runtime.IsRunning()&&Runtime.HasRetainedWerReport()&&Command!="Status"&&Command!="HcsWerReport"&&Command!="VirtualPci")
                throw winrt::hresult_error(E_PENDING,L"Review or discard the retained crash report before ending this runtime owner.");
            if(Runtime.HasVirtualPciTransition()&&Command!="VirtualPci"&&Command!="Status"&&Command!="ForcePowerOff"&&Command!="HcsWerReport")
                throw winrt::hresult_error(E_PENDING,L"The Virtual PCI outcome must be settled before another runtime mutation.");
            if (Command == "DelegatedShutdown")
            {
                auto const& limits = Request.at("Request");
                winrt::handle submittingService(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                    FALSE, limits.at("ServiceProcessId").get<DWORD>()));
                if (!submittingService || CreationTime(submittingService.get()) !=
                    limits.at("ServiceCreationTime").get<std::uint64_t>())
                    throw winrt::hresult_access_denied();
                auto verify = [&]()
                {
                    auto time = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    if (::WaitForSingleObject(submittingService.get(), 0) != WAIT_TIMEOUT || time <= 0 || static_cast<std::uint64_t>(time) >= limits.at("ExpiresUnix").get<std::uint64_t>() ||
                        ::GetTickCount64() >= limits.at("SubmitBeforeTick").get<ULONGLONG>() || Restarting ||
                        !Runtime.IsRunning() || Runtime.IsPowerTransitionPending())
                        throw winrt::hresult_error(E_PENDING);
                };
                Runtime.RequestShutdown(verify);
                return Json{{"Instance", Identity}, {"Submitted", true}};
            }
            if(Command=="VirtualPci")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING);
                auto result=Runtime.ExecuteVirtualPciRequest(Request.at("Request"));result["Instance"]=Identity;return result;
            }
            if(Command=="GuestToolMedia")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING);
                auto result=Runtime.ExecuteGuestToolMediaRequest(Request.at("Request"));
                result["Instance"]=Identity;return result;
            }
            if(Command=="GuestNetworkIPv4")
            {
                if(Restarting||!Runtime.IsRunning()||Runtime.IsPaused()||Runtime.IsPowerTransitionPending())
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"Guest IPv4 requires a running guest with no pending power transition.");
                auto const& input=Request.at("Request");
                auto result=NanaBox::RequestGuestIPv4Configuration(winrt::guid(Runtime.RuntimeId()),
                    input.at("Action").get<std::string>(),input.at("Settings"));
                result["Instance"]=Identity;return result;
            }
            if(Command=="HcsMigration"||Command=="GuestCrash"||Command=="HcsWerReport")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before migration or diagnostics.");
                auto result=Command=="HcsMigration"?Runtime.ExecuteHcsMigrationRequest(Request.at("Request")):
                    Command=="GuestCrash"?Runtime.ExecuteGuestCrashRequest(Request.at("Request")):
                    Runtime.ExecuteHcsWerReportRequest(Request.at("Request"));
                result["Instance"]=Identity;return result;
            }
            if(Command=="HcsClone")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before clone work.");
                auto result=Runtime.ExecuteHcsCloneRequest(Request.at("Request"));result["Instance"]=Identity;return result;
            }
            if (Runtime.IsPowerTransitionPending() && (Command == "Pause" || Command == "Resume" || Command == "Save"))
                throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
            if(Command=="GuestProcess")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before process work.");
                auto result=Runtime.ExecuteGuestProcessRequest(Request.at("Request"));result["Instance"]=Identity;return result;
            }
            if (Command == "NativeCheckpoint")
            {
                // This is the same serialized owner thread as power/device
                // control. HCS callbacks publish notifications only.
                if (Restarting)throw winrt::hresult_error(E_PENDING,L"A requested restart must finish before checkpoint work.");
                auto result=Runtime.ExecuteNativeCheckpointRequest(Request.at("Request"),
                    [Notification](UINT_PTR generation)
                    {Notification->Generation.store(generation);::SetEvent(Notification->Event.get());});
                result["Instance"]={{"RuntimeId",Runtime.RuntimeId()},{"ProcessId",::GetCurrentProcessId()},
                    {"ProcessCreationTime",CreationTime(::GetCurrentProcess())},{"Generation",Runtime.Generation()}};
                return result;
            }
            if (Command == "SaveConfigurationAndReload")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before saving live settings.");
                auto result=Runtime.SaveConfigurationAndReload(Request.at("ExpectedConfigurationContent").get_ref<std::string const&>(),Request.at("DesiredConfiguration"));
                result["Instance"]=Identity;return result;
            }
            if (Command == "Pause") Runtime.SetPaused(true);
            else if (Command == "Resume") Runtime.SetPaused(false);
            else if (Command == "Save") { Runtime.SaveAndStop(); Restarting = false; }
            else if (Command == "Reload") Runtime.ReloadConfiguration(Request.contains("ExpectedConfigurationContent") ?
                &Request.at("ExpectedConfigurationContent").get_ref<std::string const&>() : nullptr);
            else if (Command == "Shutdown" || Command == "Restart")
            {
                if (!(Command == "Shutdown" && Runtime.IsPowerTransitionPending())) Runtime.RequestShutdown();
                Restarting = Command == "Restart";
            }
            else if (Command == "ForcePowerOff" || Command == "ForceRestart")
            { Runtime.ForcePowerOff(); Restarting = Command == "ForceRestart"; }
            else if (Command == "SetNetworkConnection")
            {
                auto index=Request.at("Index").get<std::size_t>();
                auto const& adapters=Runtime.Configuration().NetworkAdapters;
                if(Request.contains("ExpectedEndpointId")&&(index>=adapters.size()||
                    ::_stricmp(adapters[index].EndpointId.c_str(),Request.at("ExpectedEndpointId").get<std::string>().c_str())!=0))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                        L"The network adapter list changed; refresh it before changing a connection.");
                Runtime.SetNetworkAdapterConnected(index, Request.at("Connected").get<bool>());
            }
            auto Controllers = Json::array();
            for (auto const& Controller : Runtime.Configuration().ScsiControllers)
                Controllers.push_back({{"Id", Controller.Id}, {"Name", Controller.Name}});
            // The owner updates its effective SCSI configuration only after
            // native create/modify succeeds. This does not query guest media
            // or claim independent live hardware telemetry.
            namespace ScsiInventory = NanaBox::NativeScsiInventory;
            const bool checkpointPivotUnverified=Runtime.HasUnverifiedOnlineScsiPivot();
            auto scsiEvidence = ScsiInventory::SelectEvidence(
                Runtime.Configuration().WcowUtilityVm.Configured, Runtime.IsRunning(),
                Restarting || Runtime.IsPowerTransitionPending() || Runtime.HasHcsTemplateTransition() ||
                Runtime.HasHcsMigrationTransition() || Runtime.HasVirtualPciTransition(), checkpointPivotUnverified);
            auto scsiSlots = Json::array();
            auto appendScsiSlot = [&](ScsiDeviceConfiguration const& device, ScsiInventory::Origin origin)
            {
                auto kind = ScsiInventory::Kind::Unknown;
                switch (device.Type)
                {
                case ScsiDeviceType::VirtualDisk: kind = ScsiInventory::Kind::VirtualDisk; break;
                case ScsiDeviceType::VirtualImage: kind = ScsiInventory::Kind::Dvd; break;
                case ScsiDeviceType::PhysicalDevice: kind = ScsiInventory::Kind::PhysicalDisk; break;
                default: break;
                }
                scsiSlots.push_back({{"ControllerId", device.ControllerId}, {"Location", device.Location},
                    {"Kind", ScsiInventory::KindName(kind)}, {"Origin", ScsiInventory::OriginName(origin)},
                    {"OpticalMedia", ScsiInventory::OpticalMedia(kind, !device.Path.empty())},
                    {"OpticalMediaState", ScsiInventory::OpticalMediaState(kind, !device.Path.empty(), scsiEvidence)}});
            };
            if (scsiEvidence != ScsiInventory::Evidence::NotApplicable)
            {
                for (auto const& device : Runtime.Configuration().ScsiDevices)
                    appendScsiSlot(device, ScsiInventory::Origin::Configured);
                auto const& guestTools = Runtime.TemporaryGuestToolMedia();
                if (guestTools && Runtime.IsRunning() && ScsiInventory::HasTransientInventory(scsiEvidence))
                    appendScsiSlot(*guestTools, ScsiInventory::Origin::GuestTools);
            }
            auto Adapters = Json::array();
            for (auto const& Adapter : Runtime.Configuration().NetworkAdapters)
                Adapters.push_back({{"Index", Adapters.size()}, {"EndpointId", Adapter.EndpointId},
                    {"Name", Adapter.Name}, {"NetworkId", Adapter.NetworkId}, {"Connected", Adapter.Connected},
                    {"DevicePresent", Runtime.IsNetworkDevicePresent(Adapter.EndpointId)},
                    {"RetainDisconnectedDevice", Adapter.RetainDisconnectedDevice},
                    {"PortSettingsConfigured", Adapter.PortSettings.Configured},
                    {"CanConnectLive", Runtime.IsRunning() && !Runtime.IsPaused() && !Runtime.IsPowerTransitionPending() &&
                        (!Adapter.PortSettings.Configured || Runtime.NetworkAdmissionSchemaMinor() >= 4)},
                    {"MacAddress", Adapter.MacAddress},
                    {"MacAddressMode", NanaBox::UsesDynamicMacAddress(Adapter) ? "Dynamic" : "Static"},
                    {"ExplicitMacAddressMode", !Adapter.MacAddressMode.empty()}});
            SyncSerial();
            return Json{{"SerialRelay1", winrt::to_string(serial[0].ApiPath())},
                {"SerialRelay2", winrt::to_string(serial[1].ApiPath())}, {"State", !Runtime.IsRunning() ? "Stopped" : Runtime.HasHcsTemplateTransition() ? "TemplateTransition" : Runtime.IsPowerTransitionPending() ? "Stopping" : Runtime.IsPaused() ? "Paused" : "Running"},
                {"ComPort1",Runtime.Configuration().ComPorts.ComPort1},{"ComPort2",Runtime.Configuration().ComPorts.ComPort2},{"Name", Runtime.Configuration().Name}, {"HcsIdentity",Runtime.Configuration().HcsIdentity.Describe()}, {"KernelId",Runtime.Configuration().HcsIdentity.KernelName(Runtime.Configuration().Name)}, {"RuntimeId", Runtime.RuntimeId()}, {"ProcessId", ::GetCurrentProcessId()},
                {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", Runtime.Generation()},
                {"DelegatedLaunchTicket", winrt::to_string(DelegatedTicket)},
                {"DelegatedLaunchReady", DelegatedTicket.empty() ? std::string() : winrt::to_string(ReadyEvent)},
                {"RuntimeBuildIdentity", NanaBox::RuntimeBuild::Current()},
                {"DynamicMemory", Runtime.DynamicMemoryStatus()},
                {"CacheReclaim", Runtime.CacheReclaimStatus()},
                {"ActiveHcsSchemaMinor", Runtime.ActiveHcsSchemaMinor()},
                {"NetworkAdmissionSchemaMinor", Runtime.NetworkAdmissionSchemaMinor()},
                {"SupportsNetworkEndpointIdentity", true},
                {"HcsTemplateTransition", Runtime.HasHcsTemplateTransition()},
                {"HcsMigrationTransition", Runtime.HasHcsMigrationTransition()},
                {"RetainedCrashReport", Runtime.HasRetainedWerReport()},
                {"ScsiControllers", Controllers},
                {"ScsiInventory", {{"Version", 1}, {"Evidence", ScsiInventory::EvidenceName(scsiEvidence)},
                    {"OnlineCheckpointPivotUnverified",checkpointPivotUnverified},{"HcsAttachmentsReadBack",false},
                    {"Slots", std::move(scsiSlots)}}},
                {"NetworkAdapters", Adapters}, {"RestartPending", Restarting}};
        };
        unsigned Retries = 0;
        for (;;)
        {
            try
            {
                // Reserve the listener before starting the VM; a conflicting
                // pipe or invalid security descriptor cannot strand a new VM.
                Serve(PipeName, Notification->Event.get(), ObserveExit, Dispatch,
                    L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", [&]()
                    { if (!Runtime.IsRunning()&&!Runtime.HasHcsMigrationTransition()&&!Runtime.HasRetainedWerReport()) Start(); },true);
                return 0;
            }
            catch (...)
            {
                if (!Runtime.IsRunning()&&!Runtime.HasHcsMigrationTransition()&&!Runtime.HasRetainedWerReport()) throw;
                // Retain HCS handles and owned endpoints when the listener is
                // unavailable. Reopening control must not power off its guest.
                if (++Retries <= 3 || Retries % 60 == 0)
                {
                    auto Error = Mile::WinRT::ToHResultError();
                    std::fprintf(stderr, "Runtime listener retry: 0x%08X %s\n", static_cast<unsigned>(Error.code()), winrt::to_string(Error.message()).c_str());
                }
                ::Sleep(1000);
            }
        }
    }
    catch (...)
    {
        auto Error = Mile::WinRT::ToHResultError();
        // Preserve the marker and HRESULT consumed by the service supervisor.
        // Format safely inside this noexcept worker entry; allocation failure
        // must not replace the actual native failure's process exit code.
        try
        {
            auto detail = NativeWorkerFailureMessage(NanaBox::RuntimeErrors::CurrentResponse());
            std::fprintf(stderr, "Runtime worker failed: 0x%08X %s\n", static_cast<unsigned>(Error.code()), detail.c_str());
        }
        catch (...)
        {
            std::fprintf(stderr, "Runtime worker failed: 0x%08X Runtime startup failed.\n", static_cast<unsigned>(Error.code()));
        }
        return static_cast<int>(Error.code());
    }
}

bool NanaBox::RuntimeControlSelfTest(void (*ReportPhase)(char const*) noexcept)
{
    auto Phase = [&](char const* Label) noexcept { if (ReportPhase) ReportPhase(Label); };
    try
    {
        // Exercise the same startup wrapper and one-line supervisor marker
        // payload as the worker, without calling the native HCS APIs.
        try
        {
            WithNativeStartupDiagnostics([](auto const& progress)
            {
                progress("Validating native storage devices");
                progress("Invalid/Label");
                throw winrt::hresult_error(E_ACCESSDENIED, L"mock admission failure");
            });
            return false;
        }
        catch (...)
        {
            auto response = RuntimeErrors::CurrentResponse();
            if (response.value("Operation", std::string()) != "Start" ||
                response.value("HResult", 0u) != static_cast<std::uint32_t>(E_ACCESSDENIED) ||
                NativeWorkerFailureMessage(response) !=
                    "Startup stage: Validating native storage devices\nmock admission failure")
                return false;
        }
        if (NativeWorkerFailureMessage(Json{{"Message", "legacy"}}) != "legacy") return false;
        if (RuntimeControlPipe(L"C:\\VmTests\\Guest.7b") != RuntimeControlPipe(L"c:\\vmtests\\guest.7b") ||
            RuntimeControlPipe(L"C:\\VmTests\\Guest.7b") == RuntimeControlPipe(L"C:\\VmTests\\Other.7b")) return false;
        for (auto Request : {Json{{"Version", 2}, {"Command", "Status"}},
            Json{{"Version", 1.0}, {"Command", "Status"}}, Json{{"Version", 4294967297ULL}, {"Command", "Status"}},
            Json{{"Version", 1}, {"Command", "Execute"}},
            Json{{"Version", 1}, {"Command", "Status"}, {"Path", "other"}},
            Json{{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", -1}, {"Connected", true}},
            Json{{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", 0}, {"Connected", "true"}}})
        {
            bool Rejected = false;
            try { ValidateRequest(Request); } catch (...) { Rejected = true; }
            if (!Rejected) return false;
        }
        if (ValidateRequest({{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", 0}, {"Connected", false}})
            != "SetNetworkConnection") return false;

        auto ValidIdentity = Json{{"RuntimeId", "11111111-1111-4111-8111-111111111111"},
            {"ProcessId", 1234}, {"ProcessCreationTime", 5678}, {"Generation", 9}};
        auto RequestWithIdentity = [](Json const& Identity)
        { return Json{{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", Identity}}; };
        auto RejectsRequest = [&](Json const& Request)
        {
            try { ValidateRequest(Request); return false; }
            catch (...) { return true; }
        };
        auto MissingIdentityField = ValidIdentity; MissingIdentityField.erase("Generation");
        auto ExtraIdentityField = ValidIdentity; ExtraIdentityField["Unexpected"] = 1;
        if (!RejectsRequest(RequestWithIdentity(MissingIdentityField)) || !RejectsRequest(RequestWithIdentity(ExtraIdentityField))) return false;
        for (auto const& InvalidGuid : {"", "00000000-0000-0000-0000-000000000000", "11111111111141118111111111111111",
            "11111111-1111-4111-8111-11111111111Z"})
        {
            auto Invalid = ValidIdentity; Invalid["RuntimeId"] = InvalidGuid;
            if (!RejectsRequest(RequestWithIdentity(Invalid))) return false;
        }
        auto BracedIdentity = ValidIdentity; BracedIdentity["RuntimeId"] = "{11111111-1111-4111-8111-111111111111}";
        if (RejectsRequest(RequestWithIdentity(BracedIdentity))) return false;
        for (auto const& Field : {"ProcessId", "ProcessCreationTime", "Generation"})
        {
            auto Zero = ValidIdentity; Zero[Field] = 0;
            auto Negative = ValidIdentity; Negative[Field] = -1;
            auto Float = ValidIdentity; Float[Field] = 1.5;
            auto Boolean = ValidIdentity; Boolean[Field] = true;
            if (!RejectsRequest(RequestWithIdentity(Zero)) || !RejectsRequest(RequestWithIdentity(Negative)) ||
                !RejectsRequest(RequestWithIdentity(Float)) || !RejectsRequest(RequestWithIdentity(Boolean))) return false;
        }
        auto OversizedPid = ValidIdentity; OversizedPid["ProcessId"] = static_cast<std::uint64_t>(MAXDWORD) + 1;
        if (!RejectsRequest(RequestWithIdentity(OversizedPid))) return false;
        auto MatchMismatch = [](Json const& Expected, Json const& Current)
        {
            try { RequireInstance(Expected, Current); return false; }
            catch (winrt::hresult_error const& Error)
            { return Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); }
            catch (...) { return false; }
        };
        RequireInstance(ValidIdentity, ValidIdentity);
        auto DifferentRuntimeId = ValidIdentity; DifferentRuntimeId["RuntimeId"] = "22222222-2222-4222-8222-222222222222";
        auto DifferentPid = ValidIdentity; DifferentPid["ProcessId"] = 1235;
        auto DifferentCreation = ValidIdentity; DifferentCreation["ProcessCreationTime"] = 5679;
        auto DifferentGeneration = ValidIdentity; DifferentGeneration["Generation"] = 10;
        for (auto const& Different : {DifferentRuntimeId, DifferentPid, DifferentCreation, DifferentGeneration})
            if (!MatchMismatch(Different, ValidIdentity)) return false;

        auto Exited = MakeEvent();
        GUID Id{};
        winrt::check_hresult(::CoCreateGuid(&Id));
        auto PipeName = L"\\\\.\\pipe\\NanaBox.Test.Runtime." + std::wstring(::FromGuid(Id).c_str());

        // A stale pipe owner must be rejected by the client before it writes
        // any bytes to the server. A passive private pipe records whether a
        // request frame reached it while Call performs its PID/time checks.
        GUID CurrentGuid{}; winrt::check_hresult(::CoCreateGuid(&CurrentGuid));
        Json CurrentIdentity{{"RuntimeId", winrt::to_string(::FromGuid(CurrentGuid))},
            {"ProcessId", ::GetCurrentProcessId()}, {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", 1}};
        auto ClientRejectsOwnerMismatch = [&](RuntimeControlOwner const& ExpectedOwner, Json const* ExpectedInstance,
            std::wstring const& Name)
        {
            auto Ready = MakeEvent();
            std::atomic<bool> ReceivedBytes{false};
            std::exception_ptr PassiveError;
            std::thread Passive([&]()
            {
                try
                {
                    winrt::handle ServerPipe(::CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                        1, MaximumMessage, MaximumMessage, 0, nullptr));
                    if (ServerPipe.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
                    auto ConnectedEvent = MakeEvent();
                    OVERLAPPED Connect{};
                    Connect.hEvent = ConnectedEvent.get();
                    const BOOL Connected = ::ConnectNamedPipe(ServerPipe.get(), &Connect);
                    const auto ConnectError = Connected ? ERROR_SUCCESS : ::GetLastError();
                    if (ConnectError != ERROR_SUCCESS && ConnectError != ERROR_PIPE_CONNECTED &&
                        ConnectError != ERROR_IO_PENDING)
                        winrt::throw_hresult(HRESULT_FROM_WIN32(ConnectError));
                    // The rejected client can open and close immediately. Post
                    // the server connection before allowing that client to run.
                    ::SetEvent(Ready.get());
                    if (ConnectError == ERROR_IO_PENDING)
                    {
                        const auto ConnectWait = ::WaitForSingleObject(ConnectedEvent.get(), 5000);
                        DWORD Ignored = 0;
                        if (ConnectWait != WAIT_OBJECT_0)
                        {
                            const auto WaitError = ConnectWait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ::GetLastError();
                            ::CancelIoEx(ServerPipe.get(), &Connect);
                            ::GetOverlappedResult(ServerPipe.get(), &Connect, &Ignored, TRUE);
                            winrt::throw_hresult(HRESULT_FROM_WIN32(WaitError));
                        }
                        winrt::check_bool(::GetOverlappedResult(ServerPipe.get(), &Connect, &Ignored, FALSE));
                    }
                    unsigned char Byte = 0;
                    try
                    {
                        Transfer(ServerPipe.get(), &Byte, 1, false, ::GetTickCount64() + 5000);
                        ReceivedBytes.store(true);
                    }
                    catch (winrt::hresult_error const& Error)
                    {
                        if (Error.code() != HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE) &&
                            Error.code() != HRESULT_FROM_WIN32(ERROR_PIPE_NOT_CONNECTED) &&
                            Error.code() != HRESULT_FROM_WIN32(ERROR_NO_DATA))
                            throw;
                    }
                }
                catch (...) { PassiveError = std::current_exception(); }
            });
            auto JoinPassive = Mile::ScopeExitTaskHandler([&]() { if (Passive.joinable()) Passive.join(); });
            auto Wait = ::WaitForSingleObject(Ready.get(), 5000);
            bool CorrectRevisionError = false;
            if (Wait == WAIT_OBJECT_0)
            {
                Json Request{{"Version", 1}, {"Command", "Status"}};
                if (ExpectedInstance) Request["ExpectedInstance"] = *ExpectedInstance;
                try { (void)Call(Name, Request, 5000, false, &ExpectedOwner); }
                catch (winrt::hresult_error const& Error)
                { CorrectRevisionError = Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); }
                catch (...) {}
            }
            Passive.join();
            if (PassiveError) std::rethrow_exception(PassiveError);
            return Wait == WAIT_OBJECT_0 && CorrectRevisionError && !ReceivedBytes.load();
        };
        auto CurrentOwner = RuntimeControlOwner{::GetCurrentProcessId(), CurrentIdentity.at("ProcessCreationTime").get<std::uint64_t>()};
        auto WrongPipePid = CurrentOwner; ++WrongPipePid.ProcessId;
        Phase("runtime-control-passive-pid");
        if (!ClientRejectsOwnerMismatch(WrongPipePid, nullptr, PipeName + L".Pid")) return false;
        auto WrongPipeCreation = CurrentOwner; ++WrongPipeCreation.ProcessCreationTime;
        Phase("runtime-control-passive-creation");
        if (!ClientRejectsOwnerMismatch(WrongPipeCreation, nullptr, PipeName + L".Creation")) return false;
        Phase("runtime-control-passive-conflict");
        if (!ClientRejectsOwnerMismatch(WrongPipePid, &CurrentIdentity, PipeName + L".Conflict")) return false;

        std::exception_ptr ServerError;
        unsigned Calls = 0;
        std::thread Server([&]()
        {
            try
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
                Serve(PipeName, Exited.get(), []() { return true; }, [&](Json const& Request)
                {
                    if (Request.contains("ExpectedInstance")) RequireInstance(Request.at("ExpectedInstance"), CurrentIdentity);
                    ++Calls;
                    if (Request.at("Command") == "Shutdown") ::SetEvent(Exited.get());
                    return Json{{"Echo", Request.at("Command")}};
                },
                    L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)");
            }
            catch (...) { ServerError = std::current_exception(); }
        });
        auto Join = Mile::ScopeExitTaskHandler([&]() { ::SetEvent(Exited.get()); if (Server.joinable()) Server.join(); });
        Phase("runtime-control-framed-requests");
        auto RawCall = [&](Json const& Request)
        {
            auto Pipe = OpenPipe(PipeName, ::GetTickCount64() + 10000);
            auto Deadline = ::GetTickCount64() + 10000;
            WriteMessage(Pipe.get(), Request, Deadline);
            auto Response = ReadMessage(Pipe.get(), Deadline);
            unsigned char Acknowledged = 1;
            Transfer(Pipe.get(), &Acknowledged, 1, true, Deadline);
            return Response;
        };
        auto RuntimeIdMismatch = CurrentIdentity; RuntimeIdMismatch["RuntimeId"] = "33333333-3333-4333-8333-333333333333";
        auto RuntimeIdRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimeIdMismatch}});
        auto RuntimePidMismatch = CurrentIdentity; RuntimePidMismatch["ProcessId"] = ::GetCurrentProcessId() + 1;
        auto RuntimePidRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimePidMismatch}});
        auto RuntimeCreationMismatch = CurrentIdentity;
        RuntimeCreationMismatch["ProcessCreationTime"] = CurrentIdentity.at("ProcessCreationTime").get<std::uint64_t>() + 1;
        auto RuntimeCreationRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimeCreationMismatch}});
        auto GenerationMismatch = CurrentIdentity; GenerationMismatch["Generation"] = 2;
        auto GenerationRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", GenerationMismatch}});
        auto PinnedStatus = Call(PipeName, {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", CurrentIdentity}}, 10000, false);
        auto Status = Call(PipeName, {{"Version", 1}, {"Command", "Status"}}, 10000, false);
        // Invalid wire requests must be rejected by the server itself and must
        // leave it usable. These calls intentionally bypass client validation.
        auto Invalid = Call(PipeName, {{"Version", 1}, {"Command", "Execute"}}, 10000, false);
        Json Nested = Json::object();
        for (unsigned Index = 0; Index < 24; ++Index) Nested = {{"Child", std::move(Nested)}};
        auto TooDeep = Call(PipeName, {{"Version", 1}, {"Command", "Status"}, {"Nested", Nested}}, 10000, false);
        auto StillAlive = Call(PipeName, {{"Version", 1}, {"Command", "Status"}}, 10000, false);
        auto Shutdown = Call(PipeName, {{"Version", 1}, {"Command", "Shutdown"}}, 10000, false);
        ::SetEvent(Exited.get());
        Server.join();
        // Scope-exit uses joinable since the successful path joins for ordering.
        if (ServerError) std::rethrow_exception(ServerError);
        return Status.at("Success") == true && Status.at("Echo") == "Status" &&
            RuntimeIdRejected.at("Success") == false && RuntimeIdRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            RuntimePidRejected.at("Success") == false && RuntimePidRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            RuntimeCreationRejected.at("Success") == false && RuntimeCreationRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            GenerationRejected.at("Success") == false && GenerationRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            PinnedStatus.at("Success") == true && PinnedStatus.at("Echo") == "Status" &&
            Invalid.at("Success") == false && TooDeep.at("Success") == false &&
            StillAlive.at("Echo") == "Status" && Shutdown.at("Echo") == "Shutdown" && Calls == 4;
    }
    catch (...) { return false; }
}
