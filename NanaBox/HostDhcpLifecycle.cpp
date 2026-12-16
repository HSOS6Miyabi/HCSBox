// Compile without precompiled headers: winsock2 must precede Windows.h.
#include "HostDhcpService.h"
#include "HostDhcpLifecycle.h"
#include "RuntimeStorageTrust.h"
#include "ProtectedMachineMutex.h"
#include <winrt/base.h>
#include <sddl.h>
#include <thread>
#include <map>
#include <set>
#pragma comment(lib, "iphlpapi.lib")
namespace NanaBox::HostNatDhcp
{
namespace
{
    using Json = nlohmann::json;
    bool Signaled(HANDLE event, DWORD timeout)
    {
        auto result = ::WaitForSingleObject(event, timeout);
        if (result == WAIT_OBJECT_0) return true;
        if (result == WAIT_TIMEOUT) return false;
        if (result == WAIT_FAILED) winrt::throw_last_error();
        throw winrt::hresult_error(E_UNEXPECTED, L"Unexpected DHCP lifecycle event wait result.");
    }
    struct Key
    {
        HKEY Value{};
        ~Key() { if (Value) ::RegCloseKey(Value); }
        Key() = default;
        Key(Key const&) = delete;
        Key& operator=(Key const&) = delete;
    };
    void Check(LSTATUS result) { if (result != ERROR_SUCCESS) winrt::throw_hresult(HRESULT_FROM_WIN32(result)); }
    void Open(Key& key, HKEY parent, wchar_t const* path, REGSAM access)
    {
        Check(::RegOpenKeyExW(parent, path, REG_OPTION_OPEN_LINK, access | KEY_WOW64_64KEY, &key.Value));
        DWORD linkType{};
        auto link = ::RegQueryValueExW(key.Value, L"SymbolicLinkValue", nullptr, &linkType, nullptr, nullptr);
        if (link == ERROR_SUCCESS || link == ERROR_MORE_DATA) throw winrt::hresult_access_denied();

    }
    std::wstring Canonical(std::string const& id)
    {
        auto guid = winrt::guid(id);
        if (guid == winrt::guid{}) throw winrt::hresult_invalid_argument();
        auto text = std::wstring(winrt::to_hstring(guid));
        if (text.front() == L'{') text = text.substr(1, text.size() - 2);
        if (winrt::to_string(text) != id) throw winrt::hresult_invalid_argument();
        return text;
    }
    Json Read(Key const& key)
    {
        DWORD size{}, type{};
        Check(::RegQueryValueExW(key.Value, L"Record", nullptr, &type, nullptr, &size));
        if (type != REG_SZ || size < sizeof(wchar_t) || size > 1024 * 1024 || size % sizeof(wchar_t))
            throw winrt::hresult_access_denied();
        std::vector<wchar_t> value(size / sizeof(wchar_t));
        Check(::RegQueryValueExW(key.Value, L"Record", nullptr, &type, reinterpret_cast<BYTE*>(value.data()), &size));
        if (type != REG_SZ || size != value.size() * sizeof(wchar_t) || value.back() != 0)
            throw winrt::hresult_access_denied();
        return Json::parse(winrt::to_string(std::wstring_view(value.data(), value.size() - 1)));
    }
    Json ReadRecord(std::string const& id)
    {
        Key parent, root, key; Open(parent, HKEY_LOCAL_MACHINE, L"SOFTWARE\\NanaBox", KEY_READ);
        Open(root, parent.Value, L"HostNatDhcp", KEY_READ);
        Open(key, root.Value, Canonical(id).c_str(), KEY_READ);
        auto record = Read(key);
        if (record.at("Id") != id) throw winrt::hresult_access_denied();
        return record;
    }
    std::vector<Json> Records()
    {
        std::vector<Json> result;
        Key parent, root;
        try
        {
            Open(parent, HKEY_LOCAL_MACHINE, L"SOFTWARE\\NanaBox", KEY_READ);
            Open(root, parent.Value, L"HostNatDhcp", KEY_READ);
        }
        catch (winrt::hresult_error const& error)
        { if (error.code() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return result; throw; }
        for (DWORD index = 0;; ++index)
        {
            wchar_t name[128]{}; DWORD size = ARRAYSIZE(name);
            auto status = ::RegEnumKeyExW(root.Value, index, name, &size, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS) break;
            Check(status);
            auto record = ReadRecord(winrt::to_string(std::wstring_view(name, size)));
            result.push_back(std::move(record));
        }
        return result;
    }
    bool Status(Json const& expected, char const* state, std::string const& error = {},
        LeaseEvidence::StartupSummary const* startup = nullptr)
    {
        ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1");
        Key parent, root, key; Open(parent, HKEY_LOCAL_MACHINE, L"SOFTWARE\\NanaBox", KEY_READ);
        Open(root, parent.Value, L"HostNatDhcp", KEY_READ);
        Open(key, root.Value, Canonical(expected.at("Id")).c_str(), KEY_READ | KEY_SET_VALUE);
        auto record = Read(key);
        if (record.at("Revision") != expected.at("Revision")) return false;
        record["State"] = state; record["DhcpLastError"] = error;
        record.erase("DhcpLeaseStartup");
        if (startup)
            record["DhcpLeaseStartup"] = {{"Revision", record.at("Revision")}, {"Restored", startup->Restored},
                {"Retained", startup->Retained}, {"Expired", startup->Expired}, {"Quarantined", startup->Quarantined}};
        auto text = winrt::to_hstring(record.dump());
        Check(::RegSetValueExW(key.Value, L"Record", 0, REG_SZ,
            reinterpret_cast<BYTE const*>(text.c_str()), static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))));
        return true;
    }
    ServiceBinding Bind(Json const& record)
    {
        auto state = record.at("State").get<std::string>();
        if (!record.value("DhcpApproved", false) || !record.at("Settings").value("EnableDhcp", true) || (state != "DhcpStarting" && state != "DhcpRunning" &&
            state != "DhcpStopped" && state != "DhcpFaulted")) throw winrt::hresult_access_denied();
        ServiceBinding result;
        result.NetworkId = record.at("Id"); result.ApprovalRevision = record.at("Revision");
        result.InterfaceGuid = record.at("InterfaceGuid").get<std::string>();
        // Full canonical JSON is a stable, collision-free configuration identity;
        // approval rotation must not invalidate unchanged historical leases.
        result.SettingsFingerprint = record.at("Settings").dump();
        result.Configuration = Settings::Parse(record.at("Settings"));
        // The management API validates switch ownership/type and publishes this
        // administrator-controlled HKLM journal. The native service consumes it
        // directly; starting or serving DHCP must never launch host management.
        Canonical(result.NetworkId);
        Canonical(result.ApprovalRevision);
        Canonical(record.at("SwitchId").get<std::string>());
        Canonical(result.InterfaceGuid);
        auto guid = winrt::guid(result.InterfaceGuid);
        Check(::ConvertInterfaceGuidToLuid(reinterpret_cast<GUID const*>(&guid), &result.InterfaceLuid));
        NET_IFINDEX index{}; Check(::ConvertInterfaceLuidToIndex(&result.InterfaceLuid, &index));
        if (!index) throw winrt::hresult_invalid_argument(L"DHCP interface has no native interface index.");
        // Transport checks the current interface GUID/LUID, gateway and prefix
        // before binding and before each send.
        return result;
    }
    std::filesystem::path ScopeDirectory(std::filesystem::path const& root, std::string const& id)
    {
        auto parent = root / L"Dhcp";
        auto rootGuard = RuntimeStorage::RequireProtectedStorage(root);
        auto path = parent / Canonical(id);
        PSECURITY_DESCRIPTOR descriptor{};
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
        struct Free { PSECURITY_DESCRIPTOR Value; ~Free() { ::LocalFree(Value); } } free{descriptor};
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
        if (!::CreateDirectoryW(parent.c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS) winrt::throw_last_error();
        auto guard = RuntimeStorage::RequireProtectedStorage(parent);
        if (!::CreateDirectoryW(path.c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS) winrt::throw_last_error();
        auto child = RuntimeStorage::RequireProtectedStorage(path);
        return path;
    }
    void Authorize(ServiceBinding const& binding)
    {
        ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1");
        auto record = ReadRecord(binding.NetworkId);
        if (!record.value("DhcpApproved", false) || record.at("Revision") != binding.ApprovalRevision)
            throw winrt::hresult_access_denied(L"DHCP approval was withdrawn or changed.");
        if (!record.at("Settings").value("EnableDhcp", true) ||
            record.at("InterfaceGuid") != binding.InterfaceGuid || record.at("Settings").dump() != binding.SettingsFingerprint)
            throw winrt::hresult_access_denied(L"DHCP scope identity changed.");
        auto guid = winrt::guid(binding.InterfaceGuid);
        NET_LUID current{};
        Check(::ConvertInterfaceGuidToLuid(reinterpret_cast<GUID const*>(&guid), &current));
        if (current.Value != binding.InterfaceLuid.Value) throw winrt::hresult_access_denied();
    }
}
struct Lifecycle::Impl
{
    std::filesystem::path RootPath;
    HANDLE ServiceStopping;
    winrt::handle Closing{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::thread Monitor;
    Impl(std::filesystem::path const& root, HANDLE stopping) : RootPath(root), ServiceStopping(stopping)
    {
        winrt::check_pointer(Closing.get());
        Monitor = std::thread([this] { Run(); });
    }
    ~Impl() { ::SetEvent(Closing.get()); if (Monitor.joinable()) Monitor.join(); }
    void Run() noexcept
    {
        std::map<std::string, Json> activeRecords;
        std::map<std::string, ServiceScope> cached;
        std::map<std::string, std::string> faulted;
        std::map<std::string, std::string> pendingDiagnostics;
        std::vector<Json> pendingStops;
        auto errorText = []() {
            try { throw; }
            catch (winrt::hresult_error const& e) { return winrt::to_string(e.message()); }
            catch (std::exception const& e) { return std::string(e.what()); }
            catch (...) { return std::string("DHCP authorization or lifecycle failed."); }
        };
        auto status = [](Json const& record, char const* state, std::string const& error = {}) noexcept {
            try { Status(record, state, error); } catch (...) {}
        };
        auto persistDiagnostic = [&](Json const& record) {
            auto id = record.at("Id").get<std::string>();
            auto pending = pendingDiagnostics.find(id);
            if (pending == pendingDiagnostics.end()) return;
            // A completed CAS, including a stale revision, needs no retry.
            // A registry or mutex failure leaves the diagnostic pending.
            try
            {
                Status(record, "DhcpFaulted", pending->second);
                pendingDiagnostics.erase(pending);
            }
            catch (...) {}
        };
        auto diagnose = [&](Json const& record, std::string const& error) {
            auto id = record.at("Id").get<std::string>();
            faulted[id] = record.at("Revision").get<std::string>();
            pendingDiagnostics[id] = error;
            persistDiagnostic(record);
        };
        auto provider = [&]() {
            // Acknowledge withdrawal only after the transport applied the last
            // snapshot and released old interface memberships and lease locks.
            for (auto const& record : pendingStops) status(record, "DhcpStopped");
            pendingStops.clear();
            if (Signaled(ServiceStopping, 0) || Signaled(Closing.get(), 0))
            { ::SetEvent(Closing.get()); return std::vector<ServiceScope>{}; }
            std::vector<Json> records;
            { ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1"); records = Records(); }
            std::vector<ServiceScope> desired;
            std::set<std::string> retained;
            std::set<std::string> registered;
            for (auto const& record : records)
            {
                auto id = record.at("Id").get<std::string>();
                auto revision = record.at("Revision").get<std::string>();
                registered.insert(id);
                bool approved = record.value("DhcpApproved", false) && record.at("Settings").value("EnableDhcp", true);
                if (!approved)
                {
                    pendingDiagnostics.erase(id);
                    if (activeRecords.count(id) || record.value("State", std::string()) == "DhcpStopping") pendingStops.push_back(record);
                    continue;
                }
                if (faulted.count(id) && faulted.at(id) == revision)
                {
                    persistDiagnostic(record);
                    continue;
                }
                pendingDiagnostics.erase(id);
                faulted.erase(id);
                try
                {
                    if (!cached.count(id) || cached.at(id).Binding.ApprovalRevision != revision)
                    {
                        auto binding = Bind(record);
                        auto directory = ScopeDirectory(RootPath, id);
                        cached[id] = ServiceScope{std::move(binding), std::move(directory)};
                    }
                    activeRecords[id] = record;
                    retained.insert(id);
                    desired.push_back(cached.at(id));
                }
                catch (...)
                {
                    diagnose(record, errorText());
                }
            }
            for (auto it = pendingDiagnostics.begin(); it != pendingDiagnostics.end();)
                if (!registered.count(it->first)) it = pendingDiagnostics.erase(it); else ++it;
            for (auto it = faulted.begin(); it != faulted.end();)
                if (!registered.count(it->first)) it = faulted.erase(it); else ++it;
            for (auto it = cached.begin(); it != cached.end();)
                if (!retained.count(it->first)) it = cached.erase(it); else ++it;
            for (auto it = activeRecords.begin(); it != activeRecords.end();)
                if (!retained.count(it->first)) it = activeRecords.erase(it); else ++it;
            return desired;
        };
        for (;;)
        {
        try
        {
            RunDhcpServices(provider, Closing.get(), Authorize,
                {},
                [&](ServiceBinding const& b, std::string const& error) {
                    // Revisions can rotate during an in-flight packet. Status
                    // is conditional on that revision and never overwrites it.
                    faulted[b.NetworkId] = b.ApprovalRevision;
                    auto found = activeRecords.find(b.NetworkId);
                    if (found != activeRecords.end() && found->second.at("Revision") == b.ApprovalRevision)
                        diagnose(found->second, error);
                },
                [&](ServiceBinding const& b, LeaseEvidence::StartupSummary const& startup) {
                    auto found = activeRecords.find(b.NetworkId);
                    if (found == activeRecords.end() || found->second.at("Revision") != b.ApprovalRevision ||
                        !Status(found->second, "DhcpRunning", {}, &startup))
                        throw winrt::hresult_access_denied(L"DHCP scope changed before it became ready.");
                });
            for (auto const& record : pendingStops) status(record, "DhcpStopped");
            for (auto const& entry : activeRecords) status(entry.second, "DhcpStopped");
            pendingStops.clear();
            if (!Signaled(Closing.get(), 0) && !Signaled(ServiceStopping, 0)) continue;
            return;
        }
        catch (...)
        {
            auto error = errorText();
            // Diagnose exactly the generations this transport attempted. A
            // concurrent edit must remain eligible for the next startup.
            for (auto const& entry : activeRecords)
            {
                diagnose(entry.second, error);
            }
            cached.clear(); activeRecords.clear();
            for (auto const& record : pendingStops) status(record, "DhcpStopped");
            pendingStops.clear();
            auto wait = ::WaitForSingleObject(Closing.get(), 500);
            if (wait != WAIT_TIMEOUT) return;
        }
        }
    }
};
Lifecycle::Lifecycle(std::filesystem::path const& root, void* stopping) : m_impl(std::make_unique<Impl>(root, stopping)) {}
Lifecycle::~Lifecycle() = default;
}
