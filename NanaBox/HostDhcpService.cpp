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
    void SocketCheck(int result)
    { if (result == SOCKET_ERROR) winrt::throw_hresult(HRESULT_FROM_WIN32(WSAGetLastError())); }
    uint64_t Now()
    { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    ULONG CheckInterface(ServiceBinding const& b)
    {
        MIB_IF_ROW2 row{}; row.InterfaceLuid = b.InterfaceLuid;
        winrt::check_win32(GetIfEntry2(&row));
        if (row.OperStatus != IfOperStatusUp || row.InterfaceLuid.Value != b.InterfaceLuid.Value)
            throw winrt::hresult_access_denied(L"Managed DHCP interface is unavailable.");
        MIB_UNICASTIPADDRESS_ROW address{}; InitializeUnicastIpAddressEntry(&address);
        address.InterfaceLuid = b.InterfaceLuid;
        address.Address.Ipv4.sin_family = AF_INET;
        address.Address.Ipv4.sin_addr.s_addr = htonl(b.Configuration.Gateway);
        winrt::check_win32(GetUnicastIpAddressEntry(&address));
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
        Json Load()
        {
            DWORD attributes = GetFileAttributesW(File.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) winrt::throw_last_error();
                return Json::array();
            }
            auto data = Json::parse(RuntimeStorage::ReadProtectedText(File, 4 * 1024 * 1024));
            if (data.at("Identity") != Identity())
                throw winrt::hresult_access_denied(L"DHCP lease ownership changed; explicit reconciliation is required.");
            auto leases = data.at("Leases");
            if (!leases.is_array() || leases.size() > 65536) throw winrt::hresult_invalid_argument();
            std::set<uint32_t> addresses; std::set<std::string> macs;
            Json restored = Json::array(); auto now = Now();
            for (auto const& entry : leases)
            {
                auto ip = entry.at("Address").get<uint32_t>(); auto mac = entry.at("Mac").get<std::string>();
                auto expires = entry.at("Expires").get<uint64_t>(); auto state = entry.at("State").get<std::string>();
                bool reservation = false;
                for (auto const& r : Binding.Configuration.Reservations) if (r.Mac == mac && r.Ip == ip) reservation = true;
                if (mac.size() != 12 || mac.find_first_not_of("0123456789abcdef") != std::string::npos ||
                    (!reservation && (!Binding.Configuration.Pool.Contains(ip) || Binding.Configuration.Excluded(ip))) ||
                    !Binding.Configuration.Usable(ip) || ip == Binding.Configuration.Gateway ||
                    (state != "offer" && state != "bound" && state != "declined") || !addresses.insert(ip).second || (state != "declined" && !macs.insert(mac).second))
                    throw winrt::hresult_invalid_argument(L"Invalid persisted DHCP lease.");
                // Bound future lifetime on restore, including after clock rollback.
                if (expires > now) { auto value = entry; value["Expires"] = (std::min)(expires, now + Binding.Configuration.LeaseSeconds); restored.push_back(value); }
            }
            return restored;
        }
        void Save(Json const& leases)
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
        }
    };
}
void RunDhcpService(ServiceBinding const& b, std::filesystem::path const& directory,
    HANDLE stopping, Reauthorize const& authorize, std::function<void()> const& ready)
{
    if (!stopping || !authorize || b.NetworkId.empty() || b.ApprovalRevision.empty() || b.InterfaceGuid.empty() || b.SettingsFingerprint.empty()) throw winrt::hresult_invalid_argument();
    auto initialStop = WaitForSingleObject(stopping, 0);
    if (initialStop == WAIT_OBJECT_0) return;
    if (initialStop != WAIT_TIMEOUT) winrt::throw_last_error();
    authorize(b); ULONG index = CheckInterface(b);
    LeaseStore store(directory, b); auto leases = store.Load();
    WSADATA wsa{}; winrt::check_win32(WSAStartup(MAKEWORD(2, 2), &wsa));
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    Socket socket; socket.Value = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (socket.Value == INVALID_SOCKET) SocketCheck(SOCKET_ERROR);
    BOOL yes = TRUE; DWORD timeout = 500;
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&yes), sizeof(yes)));
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<char*>(&yes), sizeof(yes)));
    SocketCheck(setsockopt(socket.Value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout)));
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_PKTINFO, reinterpret_cast<char*>(&yes), sizeof(yes)));
    // Broadcast DHCP requires wildcard local address. IP_IFLIST restricts the
    // kernel receive list to exactly the approved Internal interface.
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_IFLIST, reinterpret_cast<char*>(&yes), sizeof(yes)));
    ULONG networkIndex = htonl(index);
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_ADD_IFLIST, reinterpret_cast<char*>(&networkIndex), sizeof(networkIndex)));
    SocketCheck(setsockopt(socket.Value, IPPROTO_IP, IP_UNICAST_IF, reinterpret_cast<char*>(&networkIndex), sizeof(networkIndex)));
    sockaddr_in local{}; local.sin_family = AF_INET; local.sin_port = htons(67);
    SocketCheck(bind(socket.Value, reinterpret_cast<sockaddr*>(&local), sizeof(local)));
    LPFN_WSARECVMSG receive = nullptr; LPFN_WSASENDMSG send = nullptr; DWORD bytes = 0;
    GUID receiveId = WSAID_WSARECVMSG, sendId = WSAID_WSASENDMSG;
    SocketCheck(WSAIoctl(socket.Value, SIO_GET_EXTENSION_FUNCTION_POINTER, &receiveId, sizeof(receiveId), &receive, sizeof(receive), &bytes, nullptr, nullptr));
    SocketCheck(WSAIoctl(socket.Value, SIO_GET_EXTENSION_FUNCTION_POINTER, &sendId, sizeof(sendId), &send, sizeof(send), &bytes, nullptr, nullptr));
    authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
    auto readyStop = WaitForSingleObject(stopping, 0);
    if (readyStop == WAIT_OBJECT_0) return;
    if (readyStop != WAIT_TIMEOUT) winrt::throw_last_error();
    if (ready) ready();
    for (;;)
    {
        auto wait = WaitForSingleObject(stopping, 0);
        if (wait == WAIT_OBJECT_0) return;
        if (wait != WAIT_TIMEOUT) winrt::throw_last_error();
        authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
        std::array<char, 1500> packet{}; alignas(WSACMSGHDR) char control[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))]{};
        sockaddr_in peer{}; WSABUF buffer{static_cast<ULONG>(packet.size()), packet.data()};
        WSAMSG message{}; message.name = reinterpret_cast<sockaddr*>(&peer); message.namelen = sizeof(peer);
        message.lpBuffers = &buffer; message.dwBufferCount = 1; message.Control = {sizeof(control), control};
        DWORD received = 0;
        if (receive(socket.Value, &message, &received, nullptr, nullptr) == SOCKET_ERROR)
        {
            auto error = WSAGetLastError();
            if (error == WSAETIMEDOUT || error == WSAEMSGSIZE || error == WSAECONNRESET) continue;
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        if (message.dwFlags & (MSG_TRUNC | MSG_CTRUNC) || peer.sin_family != AF_INET || peer.sin_port != htons(68)) continue;
        bool approvedInterface = false;
        for (auto header = WSA_CMSG_FIRSTHDR(&message); header; header = WSA_CMSG_NXTHDR(&message, header))
            if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_PKTINFO && header->cmsg_len >= WSA_CMSG_LEN(sizeof(IN_PKTINFO)))
            { auto info = reinterpret_cast<IN_PKTINFO*>(WSA_CMSG_DATA(header)); approvedInterface = info->ipi_ifindex == index; }
        if (!approvedInterface) continue;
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
                winrt::check_win32(status);
        }
        authorize(b); if (CheckInterface(b) != index) throw winrt::hresult_access_denied();
        if (reply.Leases != leases) { store.Save(reply.Leases); leases = std::move(reply.Leases); }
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
        DWORD sent = 0; SocketCheck(send(socket.Value, &output, 0, &sent, nullptr, nullptr));
        if (sent != reply.Bytes.size()) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
    }
}
}
