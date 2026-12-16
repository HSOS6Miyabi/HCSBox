#pragma once

#include "NanaBox.Configuration.Specification.h"
#include <Mile.Json.h>
#include <memory>
#include <functional>
#include <atomic>
#include <string>
#include <winrt/base.h>

namespace NanaBox
{
    std::string CheckMirroredHostSupport();
    std::string QueryGuestTools(winrt::guid const& RuntimeId, std::string const& Resource);
    nlohmann::json QueryGuestLinuxLifecycle(winrt::guid const& RuntimeId, bool ShutdownOnly = false);
    nlohmann::json RequestGuestLinuxShutdown(winrt::guid const& RuntimeId,std::string const& BootId,std::string const& OperationNonce);
    nlohmann::json RequestGuestGpuMaintenance(winrt::guid const& RuntimeId,std::string const& Action,nlohmann::json const& Settings);
    nlohmann::json ManageGuestPackage(winrt::guid const& runtime, std::string const& action,
        std::string const& platform, std::wstring const& archive);
    namespace GuestNativeSetupReview { enum class Outcome; }
    GuestNativeSetupReview::Outcome ReadNativeGuestSetupStatus(winrt::guid const& runtime,
        std::function<bool()> const& stillCurrent);

    nlohmann::json ReadGuestPackageReceipt(winrt::guid const& runtime,
        std::string const& receiptId, std::string const& operation);
    nlohmann::json RequestGuestIPv4Configuration(winrt::guid const& RuntimeId,
        std::string const& Action, nlohmann::json const& Settings,
        std::shared_ptr<std::atomic<bool>> const& Cancellation = {});
    nlohmann::json QueryGuestCheckpointQuiesce(winrt::guid const& RuntimeId);
    nlohmann::json FreezeGuestCheckpoint(winrt::guid const& RuntimeId, std::string const& Epoch, std::string const& Nonce,
        std::string const& Kind = "LinuxFilesystemFreeze");
    nlohmann::json CheckGuestCheckpointLease(winrt::guid const& RuntimeId, std::string const& Epoch, std::string const& Nonce, std::string const& Token);
    nlohmann::json ObserveGuestCheckpointThaw(winrt::guid const& RuntimeId,const std::string& Epoch,
        const std::string& Nonce);
    void ThawGuestCheckpoint(winrt::guid const& RuntimeId, std::string const& Epoch, std::string const& Nonce, std::string const& Token);
    std::string RunGuestToolsAction(winrt::guid const& RuntimeId, std::string const& Action,
        std::wstring const& LocalPath, std::string const& GuestName, bool Overwrite,
        std::shared_ptr<std::atomic<bool>> const& Cancellation = {});
    void TypeGuestUnicodeText(winrt::guid const& RuntimeId, std::wstring const& Text,
        bool Enhanced, std::atomic<bool> const& Stop);
    bool GuestToolsSelfTest();
    void PrepareGuestPlan9ShareRemoval(winrt::guid const& RuntimeId, std::string const& Name, std::uint32_t Port);
    class Plan9MountManager
    {
    public:
        Plan9MountManager(winrt::guid const& RuntimeId, std::string Manifest);
        ~Plan9MountManager();
        Plan9MountManager(Plan9MountManager const&) = delete;
        Plan9MountManager& operator=(Plan9MountManager const&) = delete;
        void Update(std::string Manifest);
    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
    // Owns the HCN guest network service and the endpoints hot-added to one VM.
    class MirroredNetworking
    {
    public:
        MirroredNetworking(VirtualMachineConfiguration const& Configuration, winrt::guid const& RuntimeId);
        ~MirroredNetworking();
        MirroredNetworking(MirroredNetworking const&) = delete;
        MirroredNetworking& operator=(MirroredNetworking const&) = delete;
        std::wstring Status() const;
        std::string Diagnostics() const;
        void RequestRefresh() noexcept;
        void PauseSynchronization();
        void ResumeSynchronization();
        void DetachForSave();
        void VmExited() noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
