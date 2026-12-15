/*
 * PROJECT:    NanaBox
 * FILE:       HostCompute.h
 * PURPOSE:    Definition for the Host Compute API C++/WinRT wrapper
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#ifndef NANABOX_HOSTCOMPUTE
#define NANABOX_HOSTCOMPUTE

#if (defined(__cplusplus) && __cplusplus >= 201703L)
#elif (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L)
#else
#error "[HostCompute] You should use a C++ compiler with the C++17 standard."
#endif

#include <Windows.h>
#include <functional>
#include <computecore.h>
#include <computenetwork.h>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>

#include <winrt/Windows.Foundation.h>

#include <Mile.Helpers.CppWinRT.h>

namespace NanaBox
{
    namespace Plan9ShareFlags
    {
        enum
        {
            None = 0x00000000,
            ReadOnly = 0x00000001,
            LinuxMetadata = 0x00000004,
            CaseSensitive = 0x00000008,
            UseShareRootIdentity = 0x00000010,
            AllowOptions = 0x00000020,
            AllowSubPaths = 0x00000040,
            RestrictFileAccess = 0x00000080,
            UnlimitedConnections = 0x00000100,
        };
    }

    struct HcsOperationTraits
    {
        using type = HCS_OPERATION;

        static void close(type value) noexcept
        {
            ::HcsCloseOperation(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using HcsOperation = winrt::handle_type<HcsOperationTraits>;

    struct HcsSystemTraits
    {
        using type = HCS_SYSTEM;

        static void close(type value) noexcept
        {
            ::HcsCloseComputeSystem(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using HcsSystem = winrt::handle_type<HcsSystemTraits>;

    struct HcnNetworkTraits
    {
        using type = HCN_NETWORK;

        static void close(type value) noexcept
        {
            ::HcnCloseNetwork(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using HcnNetwork = winrt::handle_type<HcnNetworkTraits>;

    struct HcnEndpointTraits
    {
        using type = HCN_ENDPOINT;

        static void close(type value) noexcept
        {
            ::HcnCloseEndpoint(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using HcnEndpoint = winrt::handle_type<HcnEndpointTraits>;

    struct ComputeSystem : winrt::implements<ComputeSystem, IUnknown>
    {
    public:

        ComputeSystem(
            winrt::hstring const& Id,
            winrt::hstring const& Configuration);

        ComputeSystem(
            winrt::hstring const& Id);

        ComputeSystem(winrt::hstring const& Id, winrt::hstring const& Configuration,
            std::string const& NamespaceId);

        ComputeSystem(winrt::hstring const& Id, std::string const& NamespaceId);

        void Start();

        void Shutdown(std::function<void()> Accepted = {});

        void Terminate(std::function<void()> Accepted = {});

        void Pause(
            winrt::hstring const& Options = winrt::hstring());

        void Resume();

        void Save(
            winrt::hstring const& Options);

        winrt::hstring GetProperties(
            winrt::hstring const& PropertyQuery = winrt::hstring());

        // Available only on this actual successful create handle. Open/adopt
        // constructors have no evidence and cannot enroll an old VM.
        winrt::hstring SuccessfulCreateDocument() const;

        // Optional callbacks surround the actual native submission and its
        // terminal success, after local document/storage admission.
        void Modify(winrt::hstring const& Configuration,
            std::function<void()> const& BeforeSubmit = {},
            std::function<void()> const& OnSuccess = {});

        Mile::WinRT::Event<winrt::delegate<winrt::hstring>> SystemExited;
        Mile::WinRT::Event<winrt::delegate<>> SystemCrashInitiated;
        Mile::WinRT::Event<winrt::delegate<winrt::hstring>> SystemCrashReport;
        Mile::WinRT::Event<winrt::delegate<>> SystemRdpEnhancedModeStateChanged;

    private:

        HcsOperation m_Operation;
        HcsSystem m_ComputeSystem;
        winrt::hstring m_SuccessfulCreateDocument;

        static void CALLBACK ComputeSystemCallback(
            HCS_EVENT* Event,
            void* Context);
    };

    winrt::hstring HcsGetServiceProperties(
        winrt::hstring const& PropertyQuery = winrt::hstring());

    const winrt::guid DefaultSwitchId = winrt::guid(
        "C08CB7B8-9B3C-408E-8E30-5E16A3AEB444");

    const winrt::guid NanaBoxSwitchId = winrt::guid(
        "85C8668E-36FE-447F-AAE0-BA159A0142A7");

    namespace HcnNetworkFlags
    {
        enum
        {
            None = 0,
            EnableDns = 1,
            EnableDhcp = 2,
            EnableMirroring = 4,
            EnableNonPersistent = 8,
            EnablePersistent = 16,
            IsolateVSwitch = 32,
            EnableFlowSteering = 64,
            DisableSharing = 128,
            EnableFirewall = 256,
            SuppressMediaDisconnect = 512,
            DisableHostPort = 1024,
            WeakHostReceiveAdapter = 2048,
            WeakHostSendAdapter = 4096,
            EnableIov = 8192,
        };
    }

    HcnNetwork HcnCreateNetwork(
        winrt::guid const& NetworkId,
        winrt::hstring const& Settings);

    HcnNetwork HcnOpenNetwork(
        winrt::guid const& NetworkId);

    struct HostNetworkInfo
    {
        winrt::guid Id;
        winrt::hstring Name;
        winrt::hstring Type;
        std::uint32_t Flags = 0;
        winrt::hstring Properties;
    };

    enum class VmmsDiskQosPolicyMode { Keep, Clear, Select };
    struct VmmsDiskQosSettings
    {
        std::uint64_t MinimumIops = 0;
        std::uint64_t MaximumIops = 0;
        VmmsDiskQosPolicyMode PolicyMode = VmmsDiskQosPolicyMode::Keep;
        std::optional<winrt::guid> PolicyId;
    };

    struct HostGpuInfo
    {
        winrt::hstring Name;
        winrt::hstring DeviceInterface;
    };

    std::vector<HostGpuInfo> EnumeratePartitionableGpus();
    enum class GpuDriverInventoryTarget { Windows, Linux };
    winrt::hstring EnumerateGpuDriverMappings(std::vector<std::string> const& Selected, bool All,
        GpuDriverInventoryTarget Target = GpuDriverInventoryTarget::Windows);
    std::vector<HostNetworkInfo> EnumerateHostNetworks();
    HostNetworkInfo QueryHostNetwork(winrt::guid const& Id);
    winrt::hstring BuildManagedNetworkSettings(winrt::hstring const& Name, bool Firewall,
        winrt::hstring const& CustomSettings = {});
    void CreateManagedNetwork(winrt::hstring const& Name, bool Firewall,
        winrt::hstring const& CustomSettings);
    void DeleteManagedNetwork(winrt::guid const& Id);
    std::string QueryVirtualPciHostAssignableDevices(std::vector<std::string> const& Paths);

    winrt::hstring RunHostManagement(winrt::hstring const& Action, winrt::hstring const& Arguments);
    bool HostManagementSelfTest();
    void ConfigureOwnedEndpointPort(winrt::guid const& EndpointId, std::string const& Owner,
        winrt::hstring const& Settings);


    HcnEndpoint HcnCreateEndpoint(
        HcnNetwork const& NetworkHandle,
        winrt::guid const& EndpointId,
        winrt::hstring const& Settings);

    void HcnDeleteEndpoint(
        winrt::guid const& EndpointId);

    // Return an empty handle if the endpoint does not exist; reject foreign ownership.
    HcnEndpoint HcnOpenOwnedEndpoint(winrt::guid const& EndpointId, std::string const& Owner);
    void HcnDeleteOwnedEndpoint(winrt::guid const& EndpointId, std::string const& Owner);
    bool IsEndpointOwnedBy(winrt::hstring const& Properties, std::string const& Owner);

    winrt::hstring HcnQueryEndpointProperties(
        HcnEndpoint const& EndpointHandle,
        winrt::hstring const& Query = winrt::hstring());
}

namespace winrt::NanaBox
{
    using namespace ::NanaBox;
}

#endif // !NANABOX_HOSTCOMPUTE
