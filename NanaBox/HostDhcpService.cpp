// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HostDhcpService.h"
#include "HostDhcpProtocol.h"
#include "RuntimeStorageTrust.h"
#include <mswsock.h>
#include <sddl.h>
#include <winrt/base.h>
#include <chrono>
#include <set>
#include <array>
#include <algorithm>
#include <map>
#include <memory>
#include <cstring>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "advapi32.lib")
namespace NanaBox::HostNatDhcp
{
namespace
{
    struct Socket
    {
        SOCKET Value = INVALID_SOCKET;
        ~Socket() { if (Value != INVALID_SOCKET) closesocket(Value); }
    };
    [[noreturn]] void SocketError(wchar_t const* operation, int error)
    {
        auto message = std::wstring(L"DHCP ") + operation + L" failed (WSA " + std::to_wstring(error) + L").";
        throw winrt::hresult_error(HRESULT_FROM_WIN32(error), winrt::hstring(message));
    }
    void SocketCheck(int result, wchar_t const* operation)
    { if (result == SOCKET_ERROR) SocketError(operation, WSAGetLastError()); }
    void NativeCheck(ULONG result, wchar_t const* operation)
    {
        if (result == NO_ERROR) return;
        auto message = std::wstring(L"DHCP ") + operation + L" failed (Win32 " + std::to_wstring(result) + L").";
        throw winrt::hresult_error(HRESULT_FROM_WIN32(result), winrt::hstring(message));
    }
    uint64_t Now()
    { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    ULONG CheckInterface(ServiceBinding const& b)
    {
        MIB_IF_ROW2 row{}; row.InterfaceLuid = b.InterfaceLuid;
        NativeCheck(GetIfEntry2(&row), L"GetIfEntry2(interface)");
        auto expectedGuid = winrt::guid(b.InterfaceGuid);
        if (row.OperStatus != IfOperStatusUp || row.InterfaceLuid.Value != b.InterfaceLuid.Value ||
            std::memcmp(&row.InterfaceGuid, &expectedGuid, sizeof(GUID)) != 0)
            throw winrt::hresult_access_denied(L"Managed DHCP interface is unavailable.");
        MIB_UNICASTIPADDRESS_ROW address{}; InitializeUnicastIpAddressEntry(&address);
        address.InterfaceLuid = b.InterfaceLuid;
        address.Address.Ipv4.sin_family = AF_INET;
        address.Address.Ipv4.sin_addr.s_addr = htonl(b.Configuration.Gateway);
        NativeCheck(GetUnicastIpAddressEntry(&address), L"GetUnicastIpAddressEntry(gateway)");
        if (address.OnLinkPrefixLength != b.Configuration.Prefix || address.DadState != IpDadStatePreferred)
            throw winrt::hresult_access_denied(L"Managed DHCP gateway changed.");
        return row.InterfaceIndex;
    }
    struct LeaseStore
    {
        std::filesystem::path Directory, File;
        winrt::handle DirectoryGuard, Lock;
        ServiceBinding const& Binding;
        LeaseStore(std::filesystem::path const& directory, ServiceBinding const& b)
            : Directory(directory), File(directory / L"dhcp-leases.json"), Binding(b)
        {
            DirectoryGuard = RuntimeStorage::RequireProtectedStorage(Directory);
            // A held, non-shared file prevents a second service process from
            // restoring the same pool concurrently. Inherits protected ACL.
            RuntimeStorage::CheckNoReparse(Directory / L"dhcp.lock");
            Lock.attach(CreateFileW((Directory / L"dhcp.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (Lock.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO attributes{};
            winrt::check_bool(GetFileInformationByHandleEx(Lock.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)));
            if (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
        }
        Json Identity() const
        {
            return {{"Version", 1}, {"NetworkId", Binding.NetworkId},
                {"InterfaceGuid", Binding.InterfaceGuid}, {"SettingsFingerprint", Binding.SettingsFingerprint}};
        }
        Json Load(LeaseEvidence::StartupSummary& startup)
        {
            DWORD attributes = GetFileAttributesW(File.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) winrt::throw_last_error();
                return Json::array();
            }
            auto data = Json::parse(RuntimeStorage::ReadProtectedText(File, 4 * 1024 * 1024));
            startup.Restored = true;
            auto identity = data.at("Identity");
            if (LeaseEvidence::Unsigned(identity.at("Version"),1) != 1 || identity.at("NetworkId") != Binding.NetworkId ||
                identity.at("InterfaceGuid") != Binding.InterfaceGuid)
                throw winrt::hresult_access_denied(L"DHCP lease ownership changed; explicit reconciliation is required.");
            auto previous = Settings::Parse(Json::parse(identity.at("SettingsFingerprint").get<std::string>()));
            if (previous.Network != Binding.Configuration.Network || previous.Prefix != Binding.Configuration.Prefix ||
                previous.Gateway != Binding.Configuration.Gateway)
                throw winrt::hresult_access_denied(L"DHCP subnet identity changed; explicit reconciliation is required.");
            auto leases = data.at("Leases");
            if (!leases.is_array() || leases.size() > 65536) throw winrt::hresult_invalid_argument();
            std::set<uint32_t> addresses; std::set<std::string> macs;
            Json restored = Json::array(); auto now = Now();
            for (auto const& entry : leases)
            {
                auto [ip,mac,expires,state]=LeaseEvidence::Decode(entry);
                bool reservation = false;
                for (auto const& r : Binding.Configuration.Reservations) if (r.Mac == mac && r.Ip == ip) reservation = true;
                if (!Binding.Configuration.Usable(ip) || ip == Binding.Configuration.Gateway ||
                    !addresses.insert(ip).second || (state != "declined" && !macs.insert(mac).second))
                    throw winrt::hresult_invalid_argument(L"Invalid persisted DHCP lease.");
                // Preserve outstanding ownership across pool/reservation edits.
                // Ineligible historical leases become quarantines until their
                // original expiry; a shorter new lease must not free them early.
                if (expires > now)
                {
                    auto value = entry;
                    value["Address"] = ip;
                    bool foreign = false, movedReservation = false;
                    for (auto const& r : Binding.Configuration.Reservations)
                    {
                        if (r.Ip == ip && r.Mac != mac) foreign = true;
                        if (r.Mac == mac && r.Ip != ip) movedReservation = true;
                    }
                    if (foreign || movedReservation || (!reservation && (!Binding.Configuration.Pool.Contains(ip) || Binding.Configuration.Excluded(ip))))
                        value["State"] = "declined";
                    value["Expires"] = (std::min)(expires, now + uint64_t(604800));
                    startup.Observe(false, value.at("State") == "declined");
                    restored.push_back(std::move(value));
                }
                else startup.Observe(true, false);
            }
            return restored;
        }
        void Save(Json const& leases, bool verifyPublication = false)
        {
            auto text = Json{{"Identity", Identity()}, {"Leases", leases}}.dump();
            if (text.size() > 4 * 1024 * 1024) throw winrt::hresult_invalid_argument();
            // Only SYSTEM/Administrators can create or replace this leaf. The
            // directory guard prevents path replacement while publication runs.
            auto temporary = Directory / L"dhcp-leases.pending";
            RuntimeStorage::CheckNoReparse(temporary);
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            winrt::check_bool(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
            struct FreeDescriptor { PSECURITY_DESCRIPTOR Value; ~FreeDescriptor() { LocalFree(Value); } } free{descriptor};
            SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
            // A stale pending file from a crash is removed only inside protected
            // storage, after acquiring the exclusive pool lock.
            if (!DeleteFileW(temporary.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) winrt::throw_last_error();
            winrt::handle out(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &security, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
            if (out.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            DWORD written = 0;
            winrt::check_bool(WriteFile(out.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr));
            if (written != text.size()) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
            winrt::check_bool(FlushFileBuffers(out.get())); out.close();
            winrt::check_bool(MoveFileExW(temporary.c_str(), File.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
            if (verifyPublication && RuntimeStorage::ReadProtectedText(File, 4 * 1024 * 1024) != text)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), L"DHCP startup lease publication did not match protected readback.");
        }
    };
}
void RunDhcpServices(ScopeProvider const& scopes, HANDLE stopping,
    Reauthorize const& authorize, ScopeReady const& ready, ScopeFault const& fault, ScopeStartup const& startupReport)
{
    if (!stopping || !scopes || !authorize) throw winrt::hresult_invalid_argument();
    auto stopped = [&] {
        auto result = WaitForSingleObject(stopping, 0);
        if (result == WAIT_OBJECT_0) return true;
        if (result != WAIT_TIMEOUT) winrt::throw_last_error();
        return false;
    };
    if (stopped()) return;
    // Leave UDP/67 available when no switch requests our DHCP service.
    auto initial = scopes();
    while (initial.empty())
    {
        auto result = WaitForSingleObject(stopping, 500);
        if (result == WAIT_OBJECT_0) return;
        if (result != WAIT_TIMEOUT) winrt::throw_last_error();
        initial = scopes();
    }
    if (stopped()) return;
    WSADATA wsa{}; auto startup = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (startup) SocketError(L"WSAStartup(2.2)", startup);
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    Socket socket; socket.Value = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (socket.Value == INVALID_SOCKET) SocketCheck(SOCKET_ERROR, L"WSASocketW(UDP/IPv4)");
    BOOL yes = TRUE; DWORD timeout = 500;
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&yes), sizeof(yes)), L"setsockopt(SO_EXCLUSIVEADDRUSE)");
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<char*>(&yes), sizeof(yes)), L"setsockopt(SO_BROADCAST)");
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout)), L"setsockopt(SO_RCVTIMEO)");
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_PKTINFO, reinterpret_cast<char*>(&yes), sizeof(yes)), L"setsockopt(IP_PKTINFO)");
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_IFLIST, reinterpret_cast<char*>(&yes), sizeof(yes)), L"setsockopt(IP_IFLIST)");
    sockaddr_in local{}; local.sin_family = AF_INET; local.sin_port = htons(67);
    SocketCheck(bind(socket.Value, reinterpret_cast<sockaddr*>(&local), sizeof(local)), L"bind(0.0.0.0:67)");
    LPFN_WSARECVMSG receive = nullptr; LPFN_WSASENDMSG send = nullptr; DWORD bytes = 0;
    GUID receiveId = WSAID_WSARECVMSG, sendId = WSAID_WSASENDMSG;
    SocketCheck(WSAIoctl(socket.Value, SIO_GET_EXTENSION_FUNCTION_POINTER, &receiveId, sizeof(receiveId), &receive, sizeof(receive), &bytes, nullptr, nullptr), L"WSAIoctl(WSARecvMsg)");
    SocketCheck(WSAIoctl(socket.Value, SIO_GET_EXTENSION_FUNCTION_POINTER, &sendId, sizeof(sendId), &send, sizeof(send), &bytes, nullptr, nullptr), L"WSAIoctl(WSASendMsg)");
    struct Scope
    {
        ServiceBinding Binding;
        std::filesystem::path Directory;
        LeaseStore Store;
        LeaseEvidence::StartupSummary Startup;
        Json Leases;
        explicit Scope(ServiceScope const& scope) : Binding(scope.Binding), Directory(scope.Directory),
            Store(Directory, Binding), Leases(Store.Load(Startup)) { Store.Save(Leases, true); }
    };
    std::map<ULONG, std::unique_ptr<Scope>> active;
    std::set<std::pair<std::string, std::string>> failed;
    auto report = [&](ServiceBinding const& b, std::string const& error) {
        failed.emplace(b.NetworkId, b.ApprovalRevision);
        if (fault) fault(b, error);
    };
    auto interfaceOption = [&](int option, ULONG index) {
        // IP_ADD_IFLIST/IP_DEL_IFLIST consume a host-order interface index.
        // IP_UNICAST_IF uses network order, but is a different socket option.
        SocketCheck(setsockopt(socket.Value, IPPROTO_IP, option,
            reinterpret_cast<char*>(&index), sizeof(index)),
            option == IP_ADD_IFLIST ? L"setsockopt(IP_ADD_IFLIST)" : L"setsockopt(IP_DEL_IFLIST)");
    };
    auto errorText = []() {
        try { throw; }
        catch (winrt::hresult_error const& e) { return winrt::to_string(e.message()); }
        catch (std::exception const& e) { return std::string(e.what()); }
        catch (...) { return std::string("DHCP scope failed."); }
    };
    for (;;)
    {
        if (stopped()) return;
        auto desired = initial.empty() ? scopes() : std::move(initial);
        initial.clear();
        if (stopped()) return;
        for (auto it = active.begin(); it != active.end();)
        {
            auto const& current = *it->second;
            auto found = std::find_if(desired.begin(), desired.end(), [&](ServiceScope const& scope) {
                auto const& b = scope.Binding;
                return b.NetworkId == current.Binding.NetworkId && b.ApprovalRevision == current.Binding.ApprovalRevision &&
                    b.InterfaceLuid.Value == current.Binding.InterfaceLuid.Value && b.InterfaceGuid == current.Binding.InterfaceGuid &&
                    b.SettingsFingerprint == current.Binding.SettingsFingerprint && scope.Directory == current.Directory;
            });
            if (found == desired.end()) { interfaceOption(IP_DEL_IFLIST, it->first); it = active.erase(it); }
            else ++it;
        }
        // Returning releases the sole socket. Lifecycle keeps polling and
        // starts a fresh transport when a later scope is approved.
        if (desired.empty()) return;
        std::map<ULONG, unsigned> counts;
        std::map<std::string, unsigned> networks;
        std::vector<ULONG> indexes(desired.size());
        for (size_t i = 0; i < desired.size(); ++i)
        {
            auto const& b = desired[i].Binding;
            try
            {
                if (b.NetworkId.empty() || b.ApprovalRevision.empty() || b.InterfaceGuid.empty() || b.SettingsFingerprint.empty())
                    throw winrt::hresult_invalid_argument();
                indexes[i] = CheckInterface(b); ++counts[indexes[i]]; ++networks[b.NetworkId];
            }
            catch (...)
            {
                auto error = errorText();
                for (auto it = active.begin(); it != active.end();)
                    if (it->second->Binding.NetworkId == b.NetworkId)
                    { interfaceOption(IP_DEL_IFLIST, it->first); it = active.erase(it); }
                    else ++it;
                report(b, error);
            }
        }
        for (size_t i = 0; i < desired.size(); ++i)
        {
            auto const& item = desired[i]; auto const& b = item.Binding; auto index = indexes[i];
            if (!index) continue;
            if (counts[index] != 1 || networks[b.NetworkId] != 1)
            {
                if (active.count(index)) { interfaceOption(IP_DEL_IFLIST, index); active.erase(index); }
                report(b, "DHCP scopes must have distinct network and interface identities.");
                continue;
            }
            if (active.count(index) || failed.count({b.NetworkId, b.ApprovalRevision})) continue;
            bool added = false;
            try
            {
                authorize(b);
                auto state = std::make_unique<Scope>(item);
                if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
                interfaceOption(IP_ADD_IFLIST, index); added = true;
                active.emplace(index, std::move(state));
                if (startupReport) startupReport(b, active.at(index)->Startup);
                if (ready) ready(b);
            }
            catch (...)
            {
                auto error = errorText();
                if (added) { interfaceOption(IP_DEL_IFLIST, index); active.erase(index); }
                report(b, error);
            }
        }
        std::array<char, 1500> packet{}; alignas(WSACMSGHDR) char control[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))]{};
        sockaddr_in peer{}; WSABUF buffer{static_cast<ULONG>(packet.size()), packet.data()};
        WSAMSG message{}; message.name = reinterpret_cast<sockaddr*>(&peer); message.namelen = sizeof(peer);
        message.lpBuffers = &buffer; message.dwBufferCount = 1; message.Control = {sizeof(control), control};
        DWORD received = 0;
        if (receive(socket.Value, &message, &received, nullptr, nullptr) == SOCKET_ERROR)
        {
            auto error = WSAGetLastError();
            if (error == WSAETIMEDOUT || error == WSAEMSGSIZE || error == WSAECONNRESET) continue;
            SocketError(L"WSARecvMsg", error);
        }
        if (received > packet.size() || message.dwFlags & (MSG_TRUNC | MSG_CTRUNC) ||
            peer.sin_family != AF_INET || peer.sin_port != htons(68)) continue;
        ULONG index = 0; unsigned packetInfos = 0;
        for (auto header = WSA_CMSG_FIRSTHDR(&message); header; header = WSA_CMSG_NXTHDR(&message, header))
            if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_PKTINFO && header->cmsg_len == WSA_CMSG_LEN(sizeof(IN_PKTINFO)))
            { ++packetInfos; index = reinterpret_cast<IN_PKTINFO*>(WSA_CMSG_DATA(header))->ipi_ifindex; }
        auto selected = active.find(index);
        if (packetInfos != 1 || selected == active.end()) continue;
        auto& scope = *selected->second; auto const& b = scope.Binding; auto& leases = scope.Leases;
        try
        {
            authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
            auto reply = Handle(b.Configuration, std::vector<uint8_t>(packet.begin(), packet.begin() + received), leases, Now());
            // Probe an OFFER on the exact approved interface before reserving it.
            // Successful resolution for another MAC quarantines the address. All
            // unexpected API failures stop service instead of assuming it is free.
            if (!reply.Bytes.empty() && reply.Bytes.size() > 242 && reply.Bytes[242] == 2)
            {
                auto candidate = Read32(reply.Bytes, 16);
                MIB_IPNET_ROW2 neighbor{}; neighbor.InterfaceLuid = b.InterfaceLuid;
                neighbor.Address.Ipv4.sin_family = AF_INET; neighbor.Address.Ipv4.sin_addr.s_addr = htonl(candidate);
                SOCKADDR_INET source{}; source.Ipv4.sin_family = AF_INET;
                source.Ipv4.sin_addr.s_addr = htonl(b.Configuration.Gateway);
                auto status = ResolveIpNetEntry2(&neighbor, &source);
                if (status == NO_ERROR)
                {
                    bool same = neighbor.PhysicalAddressLength == 6;
                    for (unsigned i = 0; same && i != 6; ++i) same = neighbor.PhysicalAddress[i] == static_cast<uint8_t>(packet[28 + i]);
                    if (!same)
                    {
                        for (auto& lease : reply.Leases) if (lease.at("Address") == candidate)
                        { lease["State"] = "declined"; lease["Expires"] = Now() + b.Configuration.LeaseSeconds; }
                        reply.Bytes.clear();
                    }
                }
                else if (status != ERROR_BAD_NET_NAME && status != ERROR_NOT_FOUND && status != ERROR_TIMEOUT)
                    NativeCheck(status, L"ResolveIpNetEntry2(offer conflict probe)");
            }
            authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
            if (reply.Leases != leases) { scope.Store.Save(reply.Leases); leases = std::move(reply.Leases); }
            if (reply.Bytes.empty()) continue;
            // A durable flush may take time; approval must be current at send too.
            authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
            auto sendStop = WaitForSingleObject(stopping, 0);
            if (sendStop == WAIT_OBJECT_0) return;
            if (sendStop != WAIT_TIMEOUT) winrt::throw_last_error();
            // Broadcast is valid for initial and renewal replies and avoids ARP
            // dependency before the guest has configured its address.
            sockaddr_in destination{}; destination.sin_family = AF_INET; destination.sin_port = htons(68);
            destination.sin_addr.s_addr = INADDR_BROADCAST;
            alignas(WSACMSGHDR) char outgoing[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))]{};
            WSABUF response{static_cast<ULONG>(reply.Bytes.size()), reinterpret_cast<char*>(reply.Bytes.data())};
            WSAMSG output{}; output.name = reinterpret_cast<sockaddr*>(&destination); output.namelen = sizeof(destination);
            output.lpBuffers = &response; output.dwBufferCount = 1; output.Control = {sizeof(outgoing), outgoing};
            auto header = WSA_CMSG_FIRSTHDR(&output); header->cmsg_level = IPPROTO_IP; header->cmsg_type = IP_PKTINFO;
            header->cmsg_len = WSA_CMSG_LEN(sizeof(IN_PKTINFO));
            auto info = reinterpret_cast<IN_PKTINFO*>(WSA_CMSG_DATA(header)); info->ipi_ifindex = index;
            info->ipi_addr.s_addr = htonl(b.Configuration.Gateway);
            DWORD sent = 0; SocketCheck(send(socket.Value, &output, 0, &sent, nullptr, nullptr), L"WSASendMsg(DHCP reply)");
            if (sent != reply.Bytes.size()) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        }
        catch (...)
        {
            auto binding = b; auto error = errorText();
            interfaceOption(IP_DEL_IFLIST, index); active.erase(index);
            report(binding, error);
        }
    }
}
void RunDhcpService(ServiceBinding const& binding, std::filesystem::path const& directory,
    HANDLE stopping, Reauthorize const& authorize, std::function<void()> const& ready)
{
    RunDhcpServices([&] { return std::vector<ServiceScope>{{binding, directory}}; }, stopping, authorize,
        [&](ServiceBinding const&) { if (ready) ready(); },
        [](ServiceBinding const&, std::string const& error) { throw std::runtime_error(error); });
}
}
