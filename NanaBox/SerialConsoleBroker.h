#pragma once

#include <Windows.h>
#include <sddl.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "SerialBrokerStatusQueue.h"
#include "SerialRelayPublication.h"

#pragma comment(lib, "Advapi32.lib")

namespace NanaBox
{
    // Start and Stop belong to the runtime owner thread. One worker owns all pipe I/O.
    class SerialConsoleBroker
    {
        static constexpr size_t Limit = 256 * 1024;
        static constexpr DWORD Clients = 8;

        struct Handle
        {
            HANDLE value = nullptr;
            Handle() = default;
            Handle(Handle const&) = delete;
            Handle& operator=(Handle const&) = delete;
            ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        };

        struct Operation
        {
            Handle event;
            OVERLAPPED io{};
            bool pending = false;

            Operation()
            {
                event.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                if (!event.value) throw std::bad_alloc();
            }

            OVERLAPPED* Begin()
            {
                ResetEvent(event.value);
                io = {};
                io.hEvent = event.value;
                pending = true;
                return &io;
            }

            bool Submitted(BOOL result)
            {
                if (result) SetEvent(event.value);
                else if (GetLastError() != ERROR_IO_PENDING) pending = false;
                return pending;
            }

            void Cancel(HANDLE pipe)
            {
                if (!pending) return;
                CancelIoEx(pipe, &io);
                DWORD count;
                GetOverlappedResult(pipe, &io, &count, TRUE);
                pending = false;
            }
        };

        struct Endpoint
        {
            Handle pipe;
            Operation read, write;
            bool listening = false;
            std::string lastStatus;
            DWORD discard = 0;
            char buffer[8192];
            std::string queued, sending;

            ~Endpoint() { Reset(); }

            void Reset()
            {
                read.Cancel(pipe.value);
                write.Cancel(pipe.value);
                listening = false;
                lastStatus.clear();
                discard = 0;
                queued.clear();
                sending.clear();
            }

            bool Listen()
            {
                Reset();
                DisconnectNamedPipe(pipe.value);
                listening = true;
                BOOL result = ConnectNamedPipe(pipe.value, read.Begin());
                if (!result && GetLastError() == ERROR_PIPE_CONNECTED)
                {
                    read.pending = listening = false;
                    return true;
                }
                return read.Submitted(result);
            }

            // Poll both directions once per pass so a busy peer cannot starve others.
            template<class Receive>
            bool Pump(Receive receive)
            {
                DWORD count = 0;
                if (read.pending && WaitForSingleObject(read.event.value, 0) == WAIT_OBJECT_0)
                {
                    read.pending = false;
                    if (!GetOverlappedResult(pipe.value, &read.io, &count, FALSE)) return false;
                    if (listening) listening = false;
                    else if (!receive(buffer, count)) return false;
                }
                if (listening) return true;
                if (!read.pending && !read.Submitted(ReadFile(
                    pipe.value, buffer, sizeof(buffer), nullptr, read.Begin()))) return false;

                if (write.pending && WaitForSingleObject(write.event.value, 0) == WAIT_OBJECT_0)
                {
                    write.pending = false;
                    if (!GetOverlappedResult(pipe.value, &write.io, &count, FALSE) || !count)
                        return false;
                    sending.erase(0, count);
                }
                if (write.pending) return true;
                if (sending.empty()) sending.swap(queued);
                return sending.empty() || write.Submitted(WriteFile(pipe.value,
                    sending.data(), static_cast<DWORD>(sending.size()), nullptr, write.Begin()));
            }
        };

        struct Security
        {
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            ~Security() { LocalFree(descriptor); }

            bool Init(std::wstring const& desktopSid)
            {
                Handle token;
                if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value)) return false;
                DWORD size = 0;
                GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
                std::vector<BYTE> data(size);
                if (!GetTokenInformation(token.value, TokenUser, data.data(), size, &size))
                    return false;
                LPWSTR sid = nullptr;
                if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid,
                    &sid)) return false;
                std::unique_ptr<wchar_t, decltype(&LocalFree)> owner(sid, LocalFree);
                std::wstring acl = L"D:P(A;;GA;;;SY)(A;;GA;;;";
                acl += sid;
                if (std::wstring_view(sid) == L"S-1-5-18")
                {
                    acl += L")(A;;GA;;;BA";
                    if (!desktopSid.empty())
                    {
                        PSID candidate = nullptr;
                        if (!ConvertStringSidToSidW(desktopSid.c_str(), &candidate)) return false;
                        std::unique_ptr<void, decltype(&LocalFree)> freeCandidate(candidate, LocalFree);
                        LPWSTR canonical = nullptr;
                        if (!ConvertSidToStringSidW(candidate, &canonical)) return false;
                        std::unique_ptr<wchar_t, decltype(&LocalFree)> freeCanonical(canonical, LocalFree);
                        if (desktopSid != canonical || EqualSid(candidate, reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid))
                            return false;
                        // FILE_APPEND_DATA aliases FILE_CREATE_PIPE_INSTANCE.
                        // Do not grant generic write or allow this client to
                        // register additional server-side instances.
                        acl += L")(A;;0x100183;;;" + desktopSid;
                    }
                }
                // The broker may run elevated. The same user's normal desktop
                // token must be able to write without elevating a debugger.
                acl += L")S:(ML;;NW;;;ME)";
                return ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) != FALSE;
            }
        };

        Handle stop_, wake_;
        std::thread worker_;
        SerialRelayPublication publication_;
        std::mutex mutex_;
        std::wstring api_;
        std::string output_, input_;
        bool connected_ = false;
        std::atomic<bool> paused_{ false };
        std::atomic<bool> detach_{ false };

        void Append(std::string const& bytes)
        {
            output_ += bytes;
            if (output_.size() > Limit) output_.erase(0, output_.size() - Limit);
        }

        void Status(bool connected, std::string const& message)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connected_ = connected;
            input_.clear();
            Append("\r\n[Serial] " + message + "\r\n");
        }

        bool OpenClients(Endpoint* peers, std::wstring const& desktopSid)
        {
            Security security;
            if (!security.Init(desktopSid)) return false;
            SECURITY_ATTRIBUTES attributes{ sizeof(attributes), security.descriptor, FALSE };
            auto statusPath = api_ + L".status";
            for (DWORD i = 0; i < 2 * Clients; ++i)
            {
                auto& peer = peers[i];
                peer.pipe.value = CreateNamedPipeW(i < Clients ? api_.c_str() : statusPath.c_str(),
                    PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
                    (i % Clients ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE),
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                    Clients, 16384, 16384, 0, &attributes);
                if (peer.pipe.value == INVALID_HANDLE_VALUE || !peer.Listen()) return false;
            }
            return true;
        }

        // The data and status servers live for the entire UI session. Only the
        // upstream connection is replaced when the guest disappears.
        void Run(std::wstring const& path, std::unique_ptr<Endpoint[]> peers)
        {
            std::unique_ptr<Endpoint> backend;
            ULONGLONG retry = 0;
            DWORD previous = ERROR_SUCCESS;
            std::string state;
            while (WaitForSingleObject(stop_.value, 0) == WAIT_TIMEOUT)
            {
                bool detach = detach_.exchange(false);
                bool paused = paused_.load();
                if (paused || detach)
                {
                    backend.reset();
                    retry = 0;
                    previous = ERROR_SUCCESS;
                    if (state != "paused\n") Status(false, "Serial input is suspended. Resume or start the VM to continue.");
                    state = "paused\n";
                }
                else if (!backend && GetTickCount64() >= retry)
                {
                    backend = std::make_unique<Endpoint>();
                    backend->pipe.value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                        0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED |
                        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
                    if (backend->pipe.value == INVALID_HANDLE_VALUE)
                    {
                        DWORD error = GetLastError();
                        backend.reset();
                        if (error != previous)
                            Status(false, error == ERROR_ACCESS_DENIED ? "Access to the upstream pipe was denied." :
                                error == ERROR_PIPE_BUSY ? "Upstream pipe is busy. Waiting for its current client." :
                                error == ERROR_FILE_NOT_FOUND ? "Upstream pipe is missing. Waiting for the guest." :
                                "Waiting for pipe (Windows error " + std::to_string(error) + ").");
                        previous = error;
                        state = error == ERROR_ACCESS_DENIED ? "denied\n" :
                            error == ERROR_PIPE_BUSY ? "busy\n" :
                            error == ERROR_FILE_NOT_FOUND ? "missing\n" : "waiting\n";
                        retry = GetTickCount64() + 1000;
                    }
                    else
                    {
                        // Drop any completed read and the bytes still buffered by
                        // the kernel from the previous guest or the offline interval.
                        for (DWORD i = 0; peers && i < Clients; ++i)
                        {
                            auto& peer = peers[i];
                            if (peer.listening) continue;
                            peer.read.Cancel(peer.pipe.value);
                            PeekNamedPipe(peer.pipe.value, nullptr, 0, nullptr, &peer.discard, nullptr);
                        }
                        previous = ERROR_SUCCESS;
                        state = "connected\n";
                        Status(true, "Connected.");
                    }
                }

                if (backend)
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (input_.size() <= Limit - backend->queued.size())
                    {
                        backend->queued += input_;
                        input_.clear();
                    }
                }

                for (DWORD i = 0; peers && i < 2 * Clients; ++i)
                {
                    auto& peer = peers[i];
                    if (!peer.Pump([&](char const* data, DWORD size)
                    {
                        if (i >= Clients || !backend) return true;
                        DWORD skip = size < peer.discard ? size : peer.discard;
                        peer.discard -= skip;
                        size -= skip;
                        if (size > Limit - backend->queued.size()) return false;
                        backend->queued.append(data + skip, size);
                        return true;
                    }))
                    {
                        if (!peer.Listen()) throw GetLastError();
                    }
                    if (i >= Clients && !peer.listening &&
                        !SerialBrokerStatusQueue::Enqueue(peer.lastStatus, peer.queued, state))
                    {
                        // A slow status reader must not silently miss a guest
                        // detach or permission transition before reconnect.
                        if (!peer.Listen()) throw GetLastError();
                    }
                }

                if (detach_.load() || (paused != paused_.load())) continue;
                if (backend && !backend->Pump([&](char const* data, DWORD size)
                {
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        Append(std::string(data, size));
                    }
                    for (DWORD i = 0; peers && i < Clients; ++i)
                    {
                        auto& peer = peers[i];
                        if (peer.listening) continue;
                        if (size <= Limit - peer.queued.size()) peer.queued.append(data, size);
                        else if (!peer.Listen()) throw GetLastError();
                    }
                    return true;
                }))
                {
                    backend.reset();
                    Status(false, "Disconnected. Retrying.");
                    state = "waiting\n";
                    retry = GetTickCount64() + 1000;
                    continue;
                }

                HANDLE events[2 + 2 * (2 * Clients + 1)]{ stop_.value, wake_.value };
                DWORD count = 2;
                bool workReady = false;
                auto collect = [&](Endpoint& endpoint)
                {
                    if (endpoint.read.pending) events[count++] = endpoint.read.event.value;
                    if (endpoint.write.pending) events[count++] = endpoint.write.event.value;
                    if (!endpoint.listening && (!endpoint.read.pending ||
                        (!endpoint.write.pending && !endpoint.queued.empty()))) workReady = true;
                };
                if (backend) collect(*backend);
                for (DWORD i = 0; peers && i < 2 * Clients; ++i) collect(peers[i]);
                if (workReady) continue;
                DWORD timeout = INFINITE;
                if (!backend && !paused)
                {
                    auto now = GetTickCount64();
                    timeout = retry > now ? static_cast<DWORD>(retry - now) : 0;
                }
                if (WaitForMultipleObjects(count, events, FALSE, timeout) == WAIT_FAILED)
                    throw GetLastError();
            }
        }

    public:
        SerialConsoleBroker()
        {
            stop_.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            wake_.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }

        ~SerialConsoleBroker() { Stop(); }

        void Start(std::wstring const& com1Pipe, std::wstring const& desktopSid = {})
        {
            Stop();
            output_.clear();
            if (com1Pipe.size() <= 9 || _wcsnicmp(com1Pipe.c_str(), LR"(\\.\pipe\)", 9) ||
                !_wcsnicmp(com1Pipe.c_str(), LR"(\\.\pipe\NanaBox.SerialConsole.)", std::wstring_view(LR"(\\.\pipe\NanaBox.SerialConsole.)").size()) ||
                com1Pipe.find(L'\0') != std::wstring::npos)
            {
                Status(false, "Configure a local serial named pipe.");
                return;
            }
            if (!stop_.value || !wake_.value)
            {
                Status(false, "Failed to create worker events.");
                return;
            }
            std::uint64_t hash = 14695981039346656037ULL;
            for (wchar_t c : com1Pipe)
            {
                if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
                hash = (hash ^ (c & 255)) * 1099511628211ULL;
                hash = (hash ^ (c >> 8)) * 1099511628211ULL;
            }
            api_ = LR"(\\.\pipe\NanaBox.SerialConsole.)";
            for (int shift = 60; shift >= 0; shift -= 4)
                api_ += L"0123456789abcdef"[(hash >> shift) & 15];
            ResetEvent(stop_.value);
            // Publish the API only after we own both first pipe instances.
            auto peers = std::make_unique<Endpoint[]>(2 * Clients);
            if (!OpenClients(peers.get(), desktopSid))
            {
                api_.clear();
                Status(false, "Debugger pipe unavailable.");
                return;
            }
            publication_.Launch([&]
            {
                worker_ = std::thread([this, com1Pipe, peers=std::move(peers)]() mutable
                {
                    publication_.Run([&]
                    {
                        try { Run(com1Pipe, std::move(peers)); }
                        catch (...) { Status(false, "Worker stopped unexpectedly."); }
                    });
                });
            });
        }

        void Stop()
        {
            if (worker_.joinable())
            {
                SetEvent(stop_.value);
                worker_.join();
            }
            api_.clear();
            connected_ = false;
            input_.clear();
            detach_ = false;
        }

        void Pause(bool paused)
        {
            if (paused_.exchange(paused) == paused) return;
            if (paused)
            {
                std::lock_guard<std::mutex> lock(mutex_);
                connected_ = false;
                input_.clear();
                detach_ = true;
            }
            SetEvent(wake_.value);
        }

        // The string belongs to the runtime owner; only worker liveness is
        // published across threads. A worker exit makes SyncSerial retry.
        std::wstring ApiPath() const { return publication_.Available() ? api_ : std::wstring{}; }

        std::string Drain()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            std::string bytes;
            bytes.swap(output_);
            return bytes;
        }

        void Write(std::string const& utf8)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!connected_ || paused_.load()) return;
            if (utf8.size() > Limit - input_.size())
            {
                Append("\r\n[Serial] Input queue full. Input discarded.\r\n");
                return;
            }
            input_ += utf8;
            SetEvent(wake_.value);
        }
    };
}
