// Compile without precompiled headers: winsock2 must precede Windows.h.
#include "HostDhcpService.h"
#include "HostDhcpLifecycle.h"
#include "HostCompute.h"
#include "RuntimeStorageTrust.h"
#include "ProtectedMachineMutex.h"
#include <winrt/base.h>
#include <aclapi.h>
#include <sddl.h>
#include <future>
#include <thread>
#include <chrono>
#include <optional>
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
        Check(::RegOpenKeyExW(parent, path, REG_OPTION_OPEN_LINK, access | READ_CONTROL | KEY_WOW64_64KEY, &key.Value));
        DWORD linkType{};
        auto link = ::RegQueryValueExW(key.Value, L"SymbolicLinkValue", nullptr, &linkType, nullptr, nullptr);
        if (link == ERROR_SUCCESS || link == ERROR_MORE_DATA) throw winrt::hresult_access_denied();
        DWORD size{};
        auto result = ::RegGetKeySecurity(key.Value, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, &size);
        if (result != ERROR_INSUFFICIENT_BUFFER || size > 65536) throw winrt::hresult_access_denied();
        std::vector<BYTE> bytes(size);
        Check(::RegGetKeySecurity(key.Value, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            reinterpret_cast<PSECURITY_DESCRIPTOR>(bytes.data()), &size));
        auto descriptor = reinterpret_cast<PSECURITY_DESCRIPTOR>(bytes.data());
        BYTE system[SECURITY_MAX_SID_SIZE]{}, admins[SECURITY_MAX_SID_SIZE]{};
        DWORD systemSize = sizeof(system), adminSize = sizeof(admins);
        winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &systemSize));
        winrt::check_bool(::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &adminSize));
        auto trusted = [&](PSID sid) { return ::EqualSid(sid, system) || ::EqualSid(sid, admins); };
        PSID owner{}; BOOL defaulted{}, present{}; PACL acl{};
        winrt::check_bool(::GetSecurityDescriptorOwner(descriptor, &owner, &defaulted));
        winrt::check_bool(::GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted));
        if (!owner || !trusted(owner) || !present || !acl) throw winrt::hresult_access_denied();
        for (DWORD i = 0; i < acl->AceCount; ++i)
        {
            void* raw{}; winrt::check_bool(::GetAce(acl, i, &raw));
            auto ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
            if (ace->Header.AceFlags & INHERIT_ONLY_ACE) continue;
            if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE) continue;
            // Unknown allow/object/callback ACE forms fail closed.
            if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) throw winrt::hresult_access_denied();
            constexpr ACCESS_MASK write = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK |
                DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
            if ((ace->Mask & write) && !trusted(&ace->SidStart)) throw winrt::hresult_access_denied();
        }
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
    bool Status(Json const& expected, char const* state, std::string const& error = {})
    {
        ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1");
        Key parent, root, key; Open(parent, HKEY_LOCAL_MACHINE, L"SOFTWARE\\NanaBox", KEY_READ);
        Open(root, parent.Value, L"HostNatDhcp", KEY_READ);
        Open(key, root.Value, Canonical(expected.at("Id")).c_str(), KEY_READ | KEY_SET_VALUE);
        auto record = Read(key);
        if (record.at("Revision") != expected.at("Revision")) return false;
        record["State"] = state; record["DhcpLastError"] = error;
        auto text = winrt::to_hstring(record.dump());
        Check(::RegSetValueExW(key.Value, L"Record", 0, REG_SZ,
            reinterpret_cast<BYTE const*>(text.c_str()), static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))));
        return true;
    }
    ServiceBinding Bind(Json const& record)
    {
        auto state = record.at("State").get<std::string>();
        if (!record.value("DhcpApproved", false) || (state != "DhcpStarting" && state != "DhcpRunning" &&
            state != "DhcpStopped" && state != "DhcpFaulted")) throw winrt::hresult_access_denied();
        ServiceBinding result;
        result.NetworkId = record.at("Id"); result.ApprovalRevision = record.at("Revision");
        result.InterfaceGuid = record.at("InterfaceGuid").get<std::string>();
        // Full canonical JSON is a stable, collision-free configuration identity;
        // approval rotation must not invalidate unchanged historical leases.
        result.SettingsFingerprint = record.at("Settings").dump();
        result.Configuration = Settings::Parse(record.at("Settings"));
        auto inspect = Json::parse(winrt::to_string(RunHostManagement(L"HostNatDhcpInspect",
            winrt::to_hstring(Json{{"Id", result.NetworkId}}.dump()))));
        auto observed = inspect.at("Record");
        // Inspect checks the real dedicated Internal switch, host vNIC, gateway,
        // prefix and effective WinNAT state. Never accept a caller observation.
        for (auto field : {"Id", "Revision", "SwitchId", "SwitchName", "InterfaceGuid", "NatName", "Cidr", "Settings", "MappingIds"})
            if (observed.at(field) != record.at(field)) throw winrt::hresult_access_denied();
        if (!inspect.at("NatPresent").get<bool>()) throw winrt::hresult_access_denied();
        auto guid = winrt::guid(record.at("InterfaceGuid").get<std::string>());
        Check(::ConvertInterfaceGuidToLuid(reinterpret_cast<GUID const*>(&guid), &result.InterfaceLuid));
        NET_IFINDEX index{}; Check(::ConvertInterfaceLuidToIndex(&result.InterfaceLuid, &index));
        if (index != inspect.at("InterfaceIndex").get<NET_IFINDEX>()) throw winrt::hresult_access_denied();
        return result;
    }
    std::filesystem::path ScopeDirectory(std::filesystem::path const& root, std::string const& id)
    {
        auto parent = root / L"Dhcp";
        auto guard = RuntimeStorage::RequireProtectedStorage(parent);
        auto path = parent / Canonical(id);
        PSECURITY_DESCRIPTOR descriptor{};
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
        struct Free { PSECURITY_DESCRIPTOR Value; ~Free() { ::LocalFree(Value); } } free{descriptor};
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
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
        auto current = Bind(record);
        if (current.InterfaceLuid.Value != binding.InterfaceLuid.Value) throw winrt::hresult_access_denied();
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
        winrt::handle stop(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::future<void> worker;
        std::optional<Json> active;
        std::string attempted;
        std::set<std::string> faulted;
        std::set<std::string> diagnosed;
        std::vector<Json> knownRecords;
        auto generationOf = [](Json const& record)
        { return record.at("Id").get<std::string>() + ":" + record.at("Revision").get<std::string>(); };
        auto diagnose = [&](std::vector<Json> const& records, std::string const& error) noexcept
        {
            for (auto const& record : records)
            {
                try
                {
                    if (!record.value("DhcpApproved", false)) continue;
                    auto generation = generationOf(record);
                    faulted.insert(generation); // Block startup even while diagnosis persistence is pending.
                    if (!diagnosed.contains(generation) && Status(record, "DhcpFaulted", error)) diagnosed.insert(generation);
                }
                catch (...) {}
            }
        };
        auto finish = [&](bool normal, std::string error = {})
        {
            if (!active) return;
            ::SetEvent(stop.get());
            try { if (worker.valid()) worker.get(); }
            catch (winrt::hresult_error const& e) { if (error.empty()) error = winrt::to_string(e.message()); }
            catch (std::exception const& e) { if (error.empty()) error = e.what(); }
            catch (...) { if (error.empty()) error = "DHCP worker failed."; }
            try
            {
                auto latest = ReadRecord(active->at("Id"));
                // Revocation rotates the generation; acknowledge that generation
                // only after the old socket is closed and its worker is joined.
                if (!latest.value("DhcpApproved", false)) Status(latest, "DhcpStopped", error);
                else Status(*active, normal ? "DhcpStopped" : "DhcpFaulted", error);
            }
            catch (...) {}
            active.reset();
        };
        try
        {
            winrt::check_pointer(stop.get());
            for (;;)
            {
                if (Signaled(Closing.get(), 0)) break;
                bool stopping = Signaled(ServiceStopping, 0);
                try
                {
                    std::vector<Json> records, approved;
                    { ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1"); records = Records(); }
                    knownRecords = records;
                    for (auto const& record : records) if (record.value("DhcpApproved", false)) approved.push_back(record);
                    std::vector<Json> pendingDiagnostics;
                    for (auto const& record : approved)
                        if (faulted.contains(generationOf(record))) pendingDiagnostics.push_back(record);
                    diagnose(pendingDiagnostics, "Only one approved DHCP scope is supported.");
                    // Exclusive UDP/67 transport supports exactly one scope.
                    if (approved.size() > 1)
                    {
                        constexpr char error[] = "Only one approved DHCP scope is supported.";
                        finish(false, error);
                        diagnose(approved, error);
                    }
                    else
                    {
                        auto generation = approved.empty() ? std::string() : approved[0].at("Id").get<std::string>() + ":" + approved[0].at("Revision").get<std::string>();
                        if (active && (stopping || generation != active->at("Id").get<std::string>() + ":" + active->at("Revision").get<std::string>())) finish(true);
                        if (active && worker.valid() && worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready) finish(false);
                        // A revoked scope may never have bound, or a previous service
                        // process may have exited before publishing its stop ack.
                        for (auto const& record : records)
                            if (!record.value("DhcpApproved", false) && record.value("State", std::string()) == "DhcpStopping" &&
                                (!active || active->at("Id") != record.at("Id"))) Status(record, "DhcpStopped");
                        if (stopping) attempted.clear();
                        else if (!active && !generation.empty() && generation != attempted && !faulted.contains(generation))
                        {
                            attempted = generation; active = approved[0];
                            auto binding = Bind(*active); Authorize(binding);
                            auto directory = ScopeDirectory(RootPath, binding.NetworkId);
                            ::ResetEvent(stop.get());
                            auto record = *active;
                            worker = std::async(std::launch::async, [binding, directory, event = stop.get(), record]
                            { RunDhcpService(binding, directory, event, Authorize, [record] { Status(record, "DhcpRunning"); }); });
                        }
                    }
                }
                catch (winrt::hresult_error const& error) { finish(false, winrt::to_string(error.message())); }
                catch (std::exception const& error) { finish(false, error.what()); }
                catch (...) { finish(false, "DHCP authorization or lifecycle failed."); }
                if (Signaled(Closing.get(), 500)) break;
            }
        }
        catch (...)
        {
            std::string error = "DHCP lifecycle event wait failed; the service was stopped.";
            try { throw; }
            catch (winrt::hresult_error const& e) { error += " " + winrt::to_string(e.message()); }
            catch (std::exception const& e) { error += " " + std::string(e.what()); }
            catch (...) {}
            finish(false, error);
            // A wait can fail before the first normal registry poll. Read the
            // protected approvals once for diagnostics, without starting work.
            try
            {
                ProtectedMachineMutex lock(L"Global\\NanaBox.HostNetwork.Mutation.v1");
                knownRecords = Records();
            }
            catch (...) {}
            diagnose(knownRecords, error);
            return;
        }
        finish(true);
    }
};
Lifecycle::Lifecycle(std::filesystem::path const& root, void* stopping) : m_impl(std::make_unique<Impl>(root, stopping)) {}
Lifecycle::~Lifecycle() = default;
}
