// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// This fake RPC manager exercises the generated local wire stubs and socket
// capability handoff. It does not implement or validate production policy.
#include "GuestFilesystemRpcPeer.h"
#include "GuestFilesystemDecoderToken.h"
#include <rpcasync.h>
#include <winsock2.h>
#include <windows.h>
#include <sddl.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <thread>
#include <vector>

#pragma comment(lib, "rpcrt4.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ws2_32.lib")

namespace
{
    using NanaBox::GuestFilesystemRpc::Caller;
    using NanaBox::GuestFilesystemRpc::Client;
    using NanaBox::GuestFilesystemRpc::DecoderToken;
    using NanaBox::SocketTransfer::Socket;

    constexpr std::uint64_t HighGeneration = 0x0020000000001234ULL;
    constexpr std::uint64_t HighCreationTime = 0xFEDCBA9876543210ULL;
    constexpr std::uint64_t HighApprovalRevision = 0xF123456789ABCDEFULL;

    GUID RuntimeGuid{0xA15F23C4, 0x6D78, 0x4A91, {0xB2, 0x10, 0x43, 0x98, 0x71, 0x22, 0x5E, 0x6A}};
    GUID LeaseGuid{0xB15F23C4, 0x6D78, 0x4A91, {0xB2, 0x10, 0x43, 0x98, 0x71, 0x22, 0x5E, 0x6B}};
    NBGFS_STATUS MockStatus{};
    SOCKET SourceSocket = INVALID_SOCKET;
    std::vector<BYTE> CurrentUserSid;
    std::atomic<DWORD> ExpectedReceiverPid{0};
    std::atomic<DWORD> LastCallerPid{0};
    std::atomic<unsigned> QueryCalls{0};
    std::atomic<unsigned> AcquireCalls{0};
    std::atomic<unsigned> ReleaseCalls{0};
    std::atomic<unsigned> SlowQueryMilliseconds{0};
    std::atomic<bool> SlowQueryFinished{true};
    std::atomic<int> TicketFault{0}; // 1: bad Size, 2: zero LeaseId
    std::atomic<bool> RequireRestricted{false};
    std::atomic<bool> RequireRestrictedQuery{false};
    std::atomic<bool> RestrictedQuerySeen{false};
    std::vector<BYTE> ExpectedRestrictionSid;
    std::vector<BYTE> ExpectedStartupSid;
    int Failures = 0;

    // Written only beneath the caller-created private test diagnostics folder.
    // One file per PID avoids inherited stdio and records pre-RPC entry even
    // when CREATE_NO_WINDOW gives the suite no usable console handles.
    void Phase(std::string const& Value)
    {
        wchar_t Directory[32768]{};
        auto Count = ::GetEnvironmentVariableW(L"NBGFS_RPC_TEST_DIAGNOSTICS_DIRECTORY", Directory, ARRAYSIZE(Directory));
        if (!Count || Count >= ARRAYSIZE(Directory)) return;
        auto Path = std::wstring(Directory) + L"\\process-" + std::to_wstring(::GetCurrentProcessId()) + L".log";
        auto File = ::CreateFileW(Path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE) return;
        auto Line = std::to_string(::GetTickCount64()) + " pid=" + std::to_string(::GetCurrentProcessId()) + " " + Value + "\r\n";
        DWORD Written = 0;
        (void)::WriteFile(File, Line.data(), static_cast<DWORD>(Line.size()), &Written, nullptr);
        (void)::FlushFileBuffers(File);
        ::CloseHandle(File);
    }

    void PublishChild(PROCESS_INFORMATION const& Child, char const* Role)
    {
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        wchar_t Image[32768]{}; DWORD ImageChars = ARRAYSIZE(Image);
        if (!::GetProcessTimes(Child.hProcess, &Created, &Exited, &Kernel, &User) ||
            !::QueryFullProcessImageNameW(Child.hProcess, 0, Image, &ImageChars))
            throw std::runtime_error("Cannot publish exact RPC fixture child identity");
        ULARGE_INTEGER Creation{}; Creation.LowPart = Created.dwLowDateTime; Creation.HighPart = Created.dwHighDateTime;
        auto ImageBytes = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Image, static_cast<int>(ImageChars), nullptr, 0, nullptr, nullptr);
        if (!ImageBytes) throw std::runtime_error("Cannot encode exact RPC fixture child image");
        std::string ImageText(static_cast<size_t>(ImageBytes), '\0');
        if (!::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Image, static_cast<int>(ImageChars), ImageText.data(), ImageBytes, nullptr, nullptr))
            throw std::runtime_error("Cannot encode exact RPC fixture child image");
        auto Identity = std::string("owned-child role=") + Role + " pid=" + std::to_string(Child.dwProcessId) +
            " creation-filetime=" + std::to_string(Creation.QuadPart) + " image=" + ImageText;
        Phase(Identity);
        std::cout << Identity << '\n' << std::flush;
    }

    void Check(bool Value, char const* Label)
    {
        Phase(std::string(Value ? "PASS " : "FAIL ") + Label);
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Label << '\n';
    }

    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value) ::CloseHandle(Value); }
        Handle() = default;
        Handle(Handle const&) = delete;
        Handle& operator=(Handle const&) = delete;
    };

    std::vector<BYTE> SidFromText(wchar_t const* Value)
    {
        PSID Sid = nullptr;
        if (!::ConvertStringSidToSidW(Value, &Sid)) throw std::runtime_error("SID fixture setup failed");
        struct Owner { PSID Value; ~Owner() { ::LocalFree(Value); } } owner{Sid};
        auto Bytes = ::GetLengthSid(Sid);
        std::vector<BYTE> Copy(Bytes);
        if (!::CopySid(Bytes, Copy.data(), Sid)) throw std::runtime_error("SID fixture copy failed");
        return Copy;
    }

    std::vector<BYTE> CurrentProcessSid()
    {
        Handle Token;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token.Value)) throw std::runtime_error("Process token query failed");
        DWORD Bytes = 0;
        ::GetTokenInformation(Token.Value, TokenUser, nullptr, 0, &Bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(TOKEN_USER) || Bytes > 65536)
            throw std::runtime_error("Process SID query failed");
        std::vector<BYTE> Buffer(Bytes);
        if (!::GetTokenInformation(Token.Value, TokenUser, Buffer.data(), Bytes, &Bytes)) throw std::runtime_error("Process SID read failed");
        auto Sid = reinterpret_cast<TOKEN_USER*>(Buffer.data())->User.Sid;
        Bytes = ::GetLengthSid(Sid);
        std::vector<BYTE> Copy(Bytes);
        if (!::CopySid(Bytes, Copy.data(), Sid)) throw std::runtime_error("Process SID copy failed");
        return Copy;
    }

    bool HasStandardPrimaryToken()
    {
        Handle Token;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Token.Value)) return false;
        TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
        if (!::GetTokenInformation(Token.Value, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) || Elevation.TokenIsElevated)
            return false;
        BYTE Admin[SECURITY_MAX_SID_SIZE]{}; DWORD AdminBytes = sizeof(Admin); BOOL IsAdmin = FALSE;
        Handle Impersonation;
        return ::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &AdminBytes) &&
            ::DuplicateTokenEx(Token.Value, TOKEN_QUERY, nullptr, SecurityIdentification, TokenImpersonation, &Impersonation.Value) &&
            ::CheckTokenMembership(Impersonation.Value, Admin, &IsAdmin) && !IsAdmin;
    }

    NBGFS_EXPECTED_INSTANCE ExpectedInstance()
    {
        NBGFS_EXPECTED_INSTANCE Value{};
        Value.RuntimeId = RuntimeGuid;
        Value.Generation = HighGeneration;
        Value.OwnerProcessId = ::GetCurrentProcessId();
        Value.OwnerCreationTime = HighCreationTime;
        return Value;
    }

    bool SameInstance(NBGFS_EXPECTED_INSTANCE const& A, NBGFS_EXPECTED_INSTANCE const& B)
    {
        return ::IsEqualGUID(A.RuntimeId, B.RuntimeId) && A.Generation == B.Generation &&
            A.OwnerProcessId == B.OwnerProcessId && A.OwnerCreationTime == B.OwnerCreationTime;
    }

    RPC_STATUS RpcStart(RPC_STATUS Status, char const* Operation)
    {
        if (Status != RPC_S_OK) throw std::runtime_error(std::string(Operation) + " failed (RPC " + std::to_string(Status) + ")");
        return Status;
    }

    class LocalRpcHost
    {
        std::wstring Endpoint;
        bool Registered = false;
        bool Listening = false;
    public:
        explicit LocalRpcHost(std::wstring Value, PSECURITY_DESCRIPTOR SecurityDescriptor = nullptr) : Endpoint(std::move(Value))
        {
            RpcStart(::RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),
                RPC_C_PROTSEQ_MAX_REQS_DEFAULT, reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(Endpoint.c_str())), SecurityDescriptor),
                "RpcServerUseProtseqEpW");
            RpcStart(::RpcServerRegisterIfEx(NbgfsServer_NanaBoxGuestFilesystemRpc_v1_0_s_ifspec,
                nullptr, nullptr, RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT, nullptr), "RpcServerRegisterIfEx");
            Registered = true;
            RpcStart(::RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE), "RpcServerListen");
            Listening = true;
        }
        ~LocalRpcHost()
        {
            if (Listening) (void)::RpcMgmtStopServerListening(nullptr);
            if (Registered) (void)::RpcServerUnregisterIf(NbgfsServer_NanaBoxGuestFilesystemRpc_v1_0_s_ifspec, nullptr, TRUE);
        }
        LocalRpcHost(LocalRpcHost const&) = delete;
        LocalRpcHost& operator=(LocalRpcHost const&) = delete;
    };

    std::wstring NewEndpoint()
    {
        UUID Id{};
        if (::UuidCreate(&Id) != RPC_S_OK) throw std::runtime_error("Endpoint fixture generation failed");
        wchar_t Text[40]{};
        if (!::StringFromGUID2(Id, Text, static_cast<int>(std::size(Text)))) throw std::runtime_error("Endpoint fixture formatting failed");
        std::wstring Result = L"Nbgfs.";
        for (auto Ch : std::wstring_view(Text)) if (Ch != L'{' && Ch != L'}' && Ch != L'-' && Ch != L'\0') Result += Ch;
        return Result;
    }

    std::wstring SidText(PSID Sid)
    {
        LPWSTR Text = nullptr;
        if (!::ConvertSidToStringSidW(Sid, &Text)) throw std::runtime_error("Cannot construct private RPC endpoint ACL");
        struct Owner { LPWSTR Value; ~Owner(){ if(Value) ::LocalFree(Value); } } owner{Text};
        return Text;
    }

    struct LocalSecurityDescriptor
    {
        PSECURITY_DESCRIPTOR Relative = nullptr;
        SECURITY_DESCRIPTOR Absolute{};
        PSECURITY_DESCRIPTOR Value = &Absolute;
        ~LocalSecurityDescriptor(){ if(Relative) ::LocalFree(Relative); }
        LocalSecurityDescriptor() = default;
        LocalSecurityDescriptor(LocalSecurityDescriptor const&) = delete;
        LocalSecurityDescriptor& operator=(LocalSecurityDescriptor const&) = delete;
    };

    // CI's elevated source has full-access ACEs only for Administrators and
    // SYSTEM; its logon SID has read/execute. After LUA makes Administrators
    // deny-only, carrying those defaults into a process is not an ordinary
    // user launch contract. Match production's private-token/default-object
    // preparation with the exact user and SYSTEM, without a decoder capability
    // because this suite is an unrestricted ordinary-token caller fixture.
    HANDLE ProtectOrdinaryFixtureToken(HANDLE Source)
    {
        DWORD Bytes = 0;
        ::GetTokenInformation(Source, TokenUser, nullptr, 0, &Bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(TOKEN_USER) || Bytes > 65536)
            throw std::runtime_error("Cannot size private RPC fixture identity");
        std::vector<BYTE> UserData(Bytes);
        if (!::GetTokenInformation(Source, TokenUser, UserData.data(), Bytes, &Bytes))
            throw std::runtime_error("Cannot read private RPC fixture identity");
        auto User = reinterpret_cast<TOKEN_USER*>(UserData.data())->User.Sid;
        auto System = SidFromText(L"S-1-5-18");
        EXPLICIT_ACCESSW Entries[2]{};
        PSID Trustees[]{System.data(), User};
        for (size_t Index = 0; Index < std::size(Entries); ++Index)
        {
            Entries[Index].grfAccessPermissions = TOKEN_ALL_ACCESS;
            Entries[Index].grfAccessMode = SET_ACCESS;
            Entries[Index].Trustee.TrusteeForm = TRUSTEE_IS_SID;
            Entries[Index].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
            Entries[Index].Trustee.ptstrName = static_cast<LPWSTR>(Trustees[Index]);
        }
        struct Acl { PACL Value = nullptr; ~Acl() { ::LocalFree(Value); } } TokenAcl;
        auto Error = ::SetEntriesInAclW(ARRAYSIZE(Entries), Entries, nullptr, &TokenAcl.Value);
        if (Error != ERROR_SUCCESS) throw std::runtime_error("Cannot protect private RPC fixture token (Win32 " + std::to_string(Error) + ")");
        SECURITY_DESCRIPTOR Descriptor{};
        if (!::InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !::SetSecurityDescriptorDacl(&Descriptor, TRUE, TokenAcl.Value, FALSE) ||
            !::SetSecurityDescriptorControl(&Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
            throw std::runtime_error("Cannot protect private RPC fixture token descriptor");
        SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), &Descriptor, FALSE};
        Handle Copy;
        // Source is our own primary LUA token. No linked impersonation token
        // or increased impersonation level is involved in this duplication.
        if (!::DuplicateTokenEx(Source, TOKEN_ALL_ACCESS, &Attributes, SecurityImpersonation, TokenPrimary, &Copy.Value))
            throw std::runtime_error("Cannot duplicate protected private RPC fixture primary (Win32 " + std::to_string(::GetLastError()) + ")");
        for (auto& Entry : Entries) Entry.grfAccessPermissions = GENERIC_ALL;
        Acl DefaultAcl;
        Error = ::SetEntriesInAclW(ARRAYSIZE(Entries), Entries, nullptr, &DefaultAcl.Value);
        if (Error != ERROR_SUCCESS) throw std::runtime_error("Cannot prepare private RPC fixture default ACL (Win32 " + std::to_string(Error) + ")");
        TOKEN_DEFAULT_DACL Default{DefaultAcl.Value};
        if (!::SetTokenInformation(Copy.Value, TokenDefaultDacl, &Default, sizeof(Default)))
            throw std::runtime_error("Cannot assign private RPC fixture default ACL (Win32 " + std::to_string(::GetLastError()) + ")");
        return std::exchange(Copy.Value, nullptr);
    }

    void BuildRestrictedEndpointSecurity(PSID User, PSID Restriction, LocalSecurityDescriptor& Result)
    {
        auto Sddl = std::wstring(L"O:") + SidText(User) + L"G:BUD:P(A;;GA;;;SY)(A;;GA;;;" + SidText(User) +
            L")(A;;GA;;;" + SidText(Restriction) + L")";
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Result.Relative, nullptr))
            throw std::runtime_error("Cannot create exact restricted RPC endpoint descriptor");
        if (!::IsValidSecurityDescriptor(Result.Relative)) throw std::runtime_error("Generated RPC endpoint descriptor is invalid");
        BOOL Present = FALSE, Defaulted = FALSE; PACL Dacl = nullptr;
        PSID Owner=nullptr,Group=nullptr;
        if (!::GetSecurityDescriptorOwner(Result.Relative,&Owner,&Defaulted)||!Owner||!::EqualSid(Owner,User)||
            !::GetSecurityDescriptorGroup(Result.Relative,&Group,&Defaulted)||!Group||!::IsWellKnownSid(Group,WinBuiltinUsersSid)||
            !::GetSecurityDescriptorDacl(Result.Relative, &Present, &Dacl, &Defaulted) || !Present || !Dacl || Dacl->AceCount != 3)
            throw std::runtime_error("Private RPC endpoint descriptor has an unexpected ACE set");
        bool System=false,Source=false,Restricted=false;
        for (DWORD Index=0; Index<Dacl->AceCount; ++Index)
        {
            void* Raw=nullptr;
            if (!::GetAce(Dacl,Index,&Raw)) throw std::runtime_error("Cannot inspect private RPC endpoint ACL");
            auto Ace=static_cast<ACCESS_ALLOWED_ACE*>(Raw);
            if (Ace->Header.AceType!=ACCESS_ALLOWED_ACE_TYPE) throw std::runtime_error("Private RPC endpoint ACL is not allow-only");
            auto AceSid=reinterpret_cast<PSID>(&Ace->SidStart);
            if (::IsWellKnownSid(AceSid,WinBuiltinUsersSid)||::IsWellKnownSid(AceSid,WinWorldSid))
                throw std::runtime_error("Private RPC endpoint ACL contains a broad trustee");
            if (::IsWellKnownSid(AceSid,WinLocalSystemSid)) System=true;
            else if (::EqualSid(AceSid,User)) Source=true;
            else if (::EqualSid(AceSid,Restriction)) Restricted=true;
            else throw std::runtime_error("Private RPC endpoint ACL contains an unexpected trustee");
        }
        if(!System||!Source||!Restricted) throw std::runtime_error("Private RPC endpoint ACL is missing an exact principal");
        if (!::InitializeSecurityDescriptor(&Result.Absolute,SECURITY_DESCRIPTOR_REVISION)||
            !::SetSecurityDescriptorOwner(&Result.Absolute,Owner,FALSE)||
            !::SetSecurityDescriptorGroup(&Result.Absolute,Group,FALSE)||
            !::SetSecurityDescriptorDacl(&Result.Absolute,TRUE,Dacl,FALSE)||
            !::IsValidSecurityDescriptor(&Result.Absolute))
            throw std::runtime_error("Could not create absolute RPC endpoint descriptor");
    }

    bool ServerSawFactoryRestriction(handle_t Binding)
    {
        if (::RpcImpersonateClient(Binding)!=RPC_S_OK) return false;
        bool Valid=false;
        HANDLE Token=nullptr;
        if (::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&Token))
        {
            DWORD Bytes=0; ::GetTokenInformation(Token,TokenRestrictedSids,nullptr,0,&Bytes);
            if (::GetLastError()==ERROR_INSUFFICIENT_BUFFER&&Bytes>=sizeof(DWORD)&&Bytes<=65536)
            {
                std::vector<BYTE> Data(Bytes);
                if (::GetTokenInformation(Token,TokenRestrictedSids,Data.data(),Bytes,&Bytes))
                {
                    auto Groups=reinterpret_cast<TOKEN_GROUPS const*>(Data.data());
                    bool User=false,World=false,Restriction=false,Startup=false,Unexpected=false;
                    if (Groups->GroupCount==4&&offsetof(TOKEN_GROUPS,Groups)+Groups->GroupCount*sizeof(SID_AND_ATTRIBUTES)<=Data.size())
                    {
                        for(DWORD Index=0;Index<Groups->GroupCount;++Index)
                        {
                            auto Sid=Groups->Groups[Index].Sid;
                            if (::IsWellKnownSid(Sid,WinBuiltinUsersSid)) { if (User) Unexpected=true; User=true; }
                            else if (::IsWellKnownSid(Sid,WinWorldSid)) { if (World) Unexpected=true; World=true; }
                            else if (!ExpectedRestrictionSid.empty()&&::EqualSid(Sid,ExpectedRestrictionSid.data())) { if (Restriction) Unexpected=true; Restriction=true; }
                            else if (!ExpectedStartupSid.empty()&&::EqualSid(Sid,ExpectedStartupSid.data())) { if (Startup) Unexpected=true; Startup=true; }
                            else Unexpected=true;
                        }
                        Valid=User&&World&&Restriction&&Startup&&!Unexpected;
                    }
                }
            }
            ::CloseHandle(Token);
        }
        auto Reverted=::RpcRevertToSelfEx(Binding)==RPC_S_OK;
        return Valid&&Reverted;
    }

    std::wstring ExecutablePath()
    {
        std::vector<wchar_t> Buffer(32768);
        auto Count = ::GetModuleFileNameW(nullptr, Buffer.data(), static_cast<DWORD>(Buffer.size()));
        if (!Count || Count >= Buffer.size()) throw std::runtime_error("Test executable path query failed");
        return std::wstring(Buffer.data(), Count);
    }

    std::wstring Quote(std::wstring const& Value)
    {
        std::wstring Result = L"\"";
        for (auto Ch : Value)
        {
            if (Ch == L'"') Result += L'\\';
            Result += Ch;
        }
        Result += L'\"';
        return Result;
    }

    struct ChildProcess
    {
        PROCESS_INFORMATION Info{};
        ~ChildProcess()
        {
            if (Info.hProcess)
            {
                if (::WaitForSingleObject(Info.hProcess, 0) == WAIT_TIMEOUT)
                {
                    (void)::TerminateProcess(Info.hProcess, 0xE0000001);
                    (void)::WaitForSingleObject(Info.hProcess, 5000);
                }
                ::CloseHandle(Info.hProcess);
            }
            if (Info.hThread) ::CloseHandle(Info.hThread);
        }
        ChildProcess() = default;
        ChildProcess(ChildProcess const&) = delete;
        ChildProcess& operator=(ChildProcess const&) = delete;
        ChildProcess(ChildProcess&& Other) noexcept : Info(std::exchange(Other.Info, PROCESS_INFORMATION{})) {}
        ChildProcess& operator=(ChildProcess&&) = delete;
    };

    ChildProcess SpawnChild(std::wstring const& Args, bool Suspended)
    {
        auto Exe = ExecutablePath();
        std::wstring Command = Quote(Exe) + L" " + Args;
        STARTUPINFOW Startup{}; Startup.cb = sizeof(Startup);
        ChildProcess Child;
        auto Flags = CREATE_NO_WINDOW | (Suspended ? CREATE_SUSPENDED : 0);
        if (!::CreateProcessW(Exe.c_str(), Command.data(), nullptr, nullptr, FALSE, Flags, nullptr, nullptr, &Startup, &Child.Info))
            throw std::runtime_error("Owned child process creation failed (Win32 " + std::to_string(::GetLastError()) + ")");
        PublishChild(Child.Info, Suspended ? "socket-receiver" : "exit-probe");
        return Child;
    }

    struct TcpPair { Socket Peer; Socket Source; };
    TcpPair MakeLoopbackPair()
    {
        Socket Listener(::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED));
        if (Listener.Get() == INVALID_SOCKET) throw std::runtime_error("Loopback listener creation failed");
        sockaddr_in Address{}; Address.sin_family = AF_INET; Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); Address.sin_port = 0;
        if (::bind(Listener.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR ||
            ::listen(Listener.Get(), 1) == SOCKET_ERROR) throw std::runtime_error("Loopback listener setup failed");
        int Length = sizeof(Address);
        if (::getsockname(Listener.Get(), reinterpret_cast<sockaddr*>(&Address), &Length) == SOCKET_ERROR)
            throw std::runtime_error("Loopback endpoint query failed");
        Socket Peer(::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED));
        if (Peer.Get() == INVALID_SOCKET || ::connect(Peer.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR)
            throw std::runtime_error("Loopback connect failed");
        Socket Source(::accept(Listener.Get(), nullptr, nullptr));
        if (Source.Get() == INVALID_SOCKET) throw std::runtime_error("Loopback accept failed");
        return {std::move(Peer), std::move(Source)};
    }

    void SetReceiveTimeout(SOCKET Value, DWORD Milliseconds)
    {
        if (::setsockopt(Value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&Milliseconds), sizeof(Milliseconds)) == SOCKET_ERROR)
            throw std::runtime_error("Socket timeout setup failed");
    }

    bool SendAll(SOCKET Value, char const* Data, int Length)
    {
        int Sent = 0;
        while (Sent < Length)
        {
            auto Count = ::send(Value, Data + Sent, Length - Sent, 0);
            if (Count == SOCKET_ERROR || !Count) return false;
            Sent += Count;
        }
        return true;
    }

    bool ReceiveAll(SOCKET Value, char* Data, int Length)
    {
        int Received = 0;
        while (Received < Length)
        {
            auto Count = ::recv(Value, Data + Received, Length - Received, 0);
            if (Count == SOCKET_ERROR || !Count) return false;
            Received += Count;
        }
        return true;
    }

    bool ExpectClientError(std::function<void()> const& Operation, unsigned long Code = 0)
    {
        try { Operation(); }
        catch (NanaBox::GuestFilesystemRpc::Error const& Error) { return !Code || Error.Code == Code; }
        catch (...) { return Code == 0; }
        return false;
    }

    void TestRestrictedTransportQuery(std::wstring const& Endpoint, PSID ServerSid, DecoderToken const& Decoder)
    {
        HANDLE Impersonation=nullptr;
        if (!::DuplicateTokenEx(Decoder.Get(),TOKEN_QUERY|TOKEN_IMPERSONATE,nullptr,SecurityImpersonation,TokenImpersonation,&Impersonation))
            throw std::runtime_error("Cannot prepare restricted RPC transport token");
        Handle TokenGuard; TokenGuard.Value=Impersonation;
        HANDLE Existing=nullptr;
        if (::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&Existing))
        { ::CloseHandle(Existing); throw std::runtime_error("RPC transport test thread unexpectedly already impersonates"); }
        if (::GetLastError()!=ERROR_NO_TOKEN) throw std::runtime_error("Cannot inspect RPC transport test thread token");
        if (!::SetThreadToken(nullptr,Impersonation)) throw std::runtime_error("Cannot install factory token for RPC transport test");
        struct Revert { ~Revert(){ (void)::RevertToSelf(); } } RevertToken;
        RequireRestrictedQuery=true; RestrictedQuerySeen=false;
        auto Before=QueryCalls.load();
        bool Success=false;
        try
        {
            // The client binding is intentionally created while the factory token
            // is effective; it uses static SSPI identity tracking.
            Client Restricted(Endpoint,ServerSid,3000);
            auto Status=Restricted.Query();
            Success=Status.Ready==1&&Status.ReadOnly==1&&Status.Instance.Generation==HighGeneration;
        }
        catch (NanaBox::GuestFilesystemRpc::Error const& Failure)
        {
            std::cerr<<"Restricted local RPC Query failed with RPC status "<<Failure.Code<<".\n";
        }
        RequireRestrictedQuery=false;
        Check(Success,"factory-token impersonation authenticates a pinned-server local RPC Query");
        Check(RestrictedQuerySeen.load(),"RPC server observed the factory restriction set on the caller token");
        Check(QueryCalls.load()==Before+1,"restricted RPC Query reached the mock endpoint manager");
    }

    void TestClientAndServer()
    {
        Phase("suite.endpoint-and-decoder-token.begin");
        auto Endpoint = NewEndpoint();
        auto ServerSid = CurrentProcessSid();
        Handle SourceToken;
        if (!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE,&SourceToken.Value))
            throw std::runtime_error("Cannot open source token for restricted RPC transport fixture");
        DecoderToken Factory(SourceToken.Value);
        Phase("suite.decoder-token.ready");
        ExpectedRestrictionSid.resize(::GetLengthSid(Factory.Capability()));
        if (!::CopySid(static_cast<DWORD>(ExpectedRestrictionSid.size()),ExpectedRestrictionSid.data(),Factory.Capability()))
            throw std::runtime_error("Cannot retain private RPC endpoint restriction fixture");
        auto const& StartupBytes=NanaBox::GuestFilesystemRpc::WinFspStartupRestriction();
        ExpectedStartupSid.resize(::GetLengthSid(const_cast<BYTE*>(StartupBytes.data())));
        if (!::CopySid(static_cast<DWORD>(ExpectedStartupSid.size()),ExpectedStartupSid.data(),const_cast<BYTE*>(StartupBytes.data())))
            throw std::runtime_error("Cannot retain private RPC endpoint startup restriction fixture");
        LocalSecurityDescriptor EndpointSecurity;
        BuildRestrictedEndpointSecurity(ServerSid.data(),Factory.Capability(),EndpointSecurity);
        Phase("suite.rpc-server.start");
        LocalRpcHost Host(Endpoint,EndpointSecurity.Value);
        Phase("suite.rpc-server.ready");

        Check(ExpectClientError([] { Caller NoRpcCall; }), "Caller rejects missing RPC call context");

        Client RpcClient(Endpoint, ServerSid.data(), 3000);
        auto BeforeQuery = QueryCalls.load();
        Phase("suite.query.begin");
        auto Status = RpcClient.Query();
        Phase("suite.query.end");
        Check(Status.Ready == 1 && Status.ReadOnly == 1 && std::wstring(Status.Alias) == L"mock", "Query returns authenticated status");
        Check(Status.Instance.Generation == HighGeneration && Status.Instance.OwnerCreationTime == HighCreationTime &&
            Status.ApprovalRevision == HighApprovalRevision, "Query preserves high uint64 instance and revision values");
        Check(QueryCalls.load() == BeforeQuery + 1, "Query reaches only the registered mock server");
        Phase("suite.restricted-query.begin");
        TestRestrictedTransportQuery(Endpoint,ServerSid.data(),Factory);
        Phase("suite.restricted-query.end");

        Phase("suite.wrong-server-pin.begin");
        auto WrongServerSid = SidFromText(L"S-1-5-18");
        bool WrongPinRejected = false;
        auto CallsBeforeWrongPin = QueryCalls.load();
        try { Client Wrong(Endpoint, WrongServerSid.data(), 1000); (void)Wrong.Query(); }
        catch (...) { WrongPinRejected = true; }
        Check(WrongPinRejected, "wrong pinned server SID fails closed");
        Check(QueryCalls.load() == CallsBeforeWrongPin, "wrong server pin does not fall back to the mock manager");

        Phase("suite.missing-endpoint.begin");
        auto MissingEndpoint = NewEndpoint();
        auto MissingStart = std::chrono::steady_clock::now();
        bool MissingRejected = ExpectClientError([&] {
            Client Missing(MissingEndpoint, ServerSid.data(), 250);
            (void)Missing.Query();
        });
        auto MissingElapsed = std::chrono::steady_clock::now() - MissingStart;
        Check(MissingRejected, "nonexistent endpoint is rejected");
        Check(MissingElapsed < std::chrono::seconds(5), "nonexistent endpoint failure is bounded");

        auto SlowClient = [&]() {
            SlowQueryFinished = false;
            SlowQueryMilliseconds = 400;
            auto Start = std::chrono::steady_clock::now();
            bool TimedOut = false;
            unsigned long RpcFailure = 0;
            try
            {
                Client Short(Endpoint, ServerSid.data(), 100);
                (void)Short.Query();
            }
            catch (NanaBox::GuestFilesystemRpc::Error const& Error) { TimedOut = true; RpcFailure = Error.Code; }
            catch (...) { TimedOut = true; }
            auto Elapsed = std::chrono::steady_clock::now() - Start;
            if (!TimedOut) std::cerr << "RPC timeout probe returned success after " <<
                std::chrono::duration_cast<std::chrono::milliseconds>(Elapsed).count() << " ms (configured 100 ms).\n";
            else std::cerr << "RPC timeout probe failed with code " << RpcFailure << ".\n";
            Check(TimedOut, "local RPC call deadline is enforced");
            Check(Elapsed < std::chrono::seconds(3), "local RPC timeout is bounded");
            auto WaitStart = std::chrono::steady_clock::now();
            while (!SlowQueryFinished.load() && std::chrono::steady_clock::now() - WaitStart < std::chrono::seconds(3))
                ::Sleep(5);
            Check(SlowQueryFinished.load(), "timed-out mock handler drains");
        };
        Phase("suite.slow-client.begin");
        SlowClient();
        Phase("suite.slow-client.end");

        auto Invalid = ExpectedInstance(); Invalid.Generation = 0;
        auto BeforeInvalid = AcquireCalls.load();
        Check(ExpectClientError([&] { (void)RpcClient.Acquire(Invalid); }, RPC_S_INVALID_ARG), "incomplete instance rejected locally");
        Check(AcquireCalls.load() == BeforeInvalid, "invalid instance does not reach the server");
        GUID ZeroLease{};
        Check(ExpectClientError([&] { RpcClient.Release(ZeroLease); }, RPC_S_INVALID_ARG), "zero release lease rejected locally");

        NanaBox::SocketTransfer::Ticket InvalidTransport{};
        WSAPROTOCOL_INFOW WrongTransport{}; WrongTransport.iSocketType = SOCK_DGRAM;
        std::memcpy(InvalidTransport.data(), &WrongTransport, sizeof(WrongTransport));
        bool WrongTransportRejected = false;
        try { auto Imported = NanaBox::SocketTransfer::ImportConnected(InvalidTransport, AF_INET, IPPROTO_TCP); (void)Imported; }
        catch (NanaBox::SocketTransfer::Error const&) { WrongTransportRejected = true; }
        Check(WrongTransportRejected, "ticket for wrong transport is rejected");

        Phase("suite.socket-pair.begin");
        auto Pair = MakeLoopbackPair();
        SourceSocket = Pair.Source.Get();
        SetReceiveTimeout(Pair.Peer.Get(), 8000);
        auto CurrentProcess = ::OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
            FALSE, ::GetCurrentProcessId());
        Handle CurrentHandle; CurrentHandle.Value = CurrentProcess;
        Check(CurrentHandle.Value != nullptr, "test receiver process is pinned");

        Socket Unconnected(::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED));
        bool UnconnectedRejected = false;
        if (CurrentHandle.Value)
        {
            try { (void)NanaBox::SocketTransfer::ExportConnected(Unconnected.Get(), CurrentHandle.Value); }
            catch (NanaBox::SocketTransfer::Error const&) { UnconnectedRejected = true; }
        }
        Check(UnconnectedRejected, "unconnected sender socket is rejected");

        auto DeadChild = SpawnChild(L"--exit", false);
        Check(::WaitForSingleObject(DeadChild.Info.hProcess, 5000) == WAIT_OBJECT_0, "owned dead-receiver child exits");
        bool DeadReceiverRejected = false;
        try { (void)NanaBox::SocketTransfer::ExportConnected(SourceSocket, DeadChild.Info.hProcess); }
        catch (NanaBox::SocketTransfer::Error const&) { DeadReceiverRejected = true; }
        Check(DeadReceiverRejected, "socket ticket to exited receiver is rejected");

        ExpectedReceiverPid = ::GetCurrentProcessId();
        auto WrongInstance = ExpectedInstance(); ++WrongInstance.Generation;
        auto WrongGenerationRejected = ExpectClientError([&] { (void)RpcClient.Acquire(WrongInstance); }, RPC_S_ACCESS_DENIED);
        Check(WrongGenerationRejected, "server denies mismatched runtime generation");

        TicketFault = 1;
        Check(ExpectClientError([&] { (void)RpcClient.Acquire(ExpectedInstance()); }, RPC_S_INVALID_ARG),
            "client rejects a ticket with the wrong Size");
        TicketFault = 2;
        Check(ExpectClientError([&] { (void)RpcClient.Acquire(ExpectedInstance()); }, RPC_S_INVALID_ARG),
            "client rejects a zero LeaseId");
        TicketFault = 0;

        RequireRestricted = true;
        Check(ExpectClientError([&] { (void)RpcClient.Acquire(ExpectedInstance()); }, RPC_S_ACCESS_DENIED),
            "normal RPC caller fails restricted-decoder gate");
        RequireRestricted = false;

        Phase("suite.socket-child.begin");
        auto Child = SpawnChild(L"--child " + Endpoint, true);
        ExpectedReceiverPid = Child.Info.dwProcessId;
        char const ToChild[] = "socket-handoff-parent";
        Check(SendAll(Pair.Peer.Get(), ToChild, static_cast<int>(sizeof(ToChild))), "loopback handoff sends parent payload");
        if (::ResumeThread(Child.Info.hThread) == static_cast<DWORD>(-1)) throw std::runtime_error("Cannot resume owned receiver child");
        ::CloseHandle(Child.Info.hThread); Child.Info.hThread = nullptr;

        Phase("suite.socket-child.wait");
        auto ChildWait = ::WaitForSingleObject(Child.Info.hProcess, 15000);
        Phase("suite.socket-child.wait-result=" + std::to_string(ChildWait));
        Check(ChildWait == WAIT_OBJECT_0, "socket receiver child exits within deadline");
        DWORD ChildExit = 1;
        if (ChildWait == WAIT_OBJECT_0) (void)::GetExitCodeProcess(Child.Info.hProcess, &ChildExit);
        Check(ChildExit == 0, "child imports and exchanges data on the transferred socket");
        Check(LastCallerPid == Child.Info.dwProcessId, "server caller PID came from the actual child RPC call");
        Check(ReleaseCalls == 1, "child release reaches the mock manager");

        char FromChild[sizeof("socket-handoff-child")]{};
        Check(ReceiveAll(Pair.Peer.Get(), FromChild, static_cast<int>(sizeof(FromChild))) &&
            std::memcmp(FromChild, "socket-handoff-child", sizeof(FromChild)) == 0,
            "parent receives bytes from the imported child socket");
        char AfterRevoke{};
        auto AfterCount = ::recv(Pair.Peer.Get(), &AfterRevoke, 1, 0);
        auto AfterError = AfterCount == SOCKET_ERROR ? ::WSAGetLastError() : 0;
        Check(AfterCount == 0 || (AfterCount == SOCKET_ERROR && AfterError != WSAETIMEDOUT),
            "server revoke closes the original socket peer");
    }

    int ChildMain(std::wstring const& Endpoint)
    {
        Phase("socket-child.entry");
        WSADATA Data{};
        if (::WSAStartup(MAKEWORD(2, 2), &Data) != 0) return 41;
        try
        {
            auto Sid = CurrentProcessSid();
            Client Rpc(Endpoint, Sid.data(), 5000);
            auto Status = Rpc.Query();
            if (Status.Instance.Generation != HighGeneration || Status.Instance.OwnerCreationTime != HighCreationTime ||
                Status.ApprovalRevision != HighApprovalRevision || Status.ReadOnly != 1 || std::wstring(Status.Alias) != L"mock") return 42;
            Phase("socket-child.acquire.begin");
            auto WireTicket = Rpc.Acquire(Status.Instance);
            Phase("socket-child.acquire.end");
            NanaBox::SocketTransfer::Ticket ProtocolTicket{};
            std::memcpy(ProtocolTicket.data(), WireTicket.ProtocolInfo, ProtocolTicket.size());
            auto Imported = NanaBox::SocketTransfer::ImportConnected(ProtocolTicket, AF_INET, IPPROTO_TCP);
            SetReceiveTimeout(Imported.Get(), 8000);
            char Incoming[sizeof("socket-handoff-parent")]{};
            if (!ReceiveAll(Imported.Get(), Incoming, static_cast<int>(sizeof(Incoming))) ||
                std::memcmp(Incoming, "socket-handoff-parent", sizeof(Incoming)) != 0) return 43;
            char const Outgoing[] = "socket-handoff-child";
            if (!SendAll(Imported.Get(), Outgoing, static_cast<int>(sizeof(Outgoing)))) return 44;
            Phase("socket-child.release.begin");
            Rpc.Release(WireTicket.LeaseId);
            Phase("socket-child.release.end");
            char AfterRevoke{};
            auto Count = ::recv(Imported.Get(), &AfterRevoke, 1, 0);
            auto Error = Count == SOCKET_ERROR ? ::WSAGetLastError() : 0;
            if (Count > 0 || (Count == SOCKET_ERROR && Error == WSAETIMEDOUT)) return 45;
            ::WSACleanup();
            return 0;
        }
        catch (...) { ::WSACleanup(); return 46; }
    }

    int RunIntegrationSuite()
    {
        Phase("suite.entry");
        if (!HasStandardPrimaryToken())
        {
            std::cout << "SKIP: integration suite did not receive a standard primary token.\n";
            return 77;
        }
        try
        {
            Phase("suite.winsock.begin");
            WSADATA Data{};
            if (::WSAStartup(MAKEWORD(2, 2), &Data) != 0) return 3;
            CurrentUserSid = CurrentProcessSid();
            MockStatus.Instance = ExpectedInstance();
            MockStatus.ApprovalRevision = HighApprovalRevision;
            MockStatus.Ready = 1; MockStatus.ReadOnly = 1;
            ::wcscpy_s(MockStatus.Alias, L"mock");
            Phase("suite.transport-tests.begin");
            TestClientAndServer();
            Phase("suite.transport-tests.end");
            ::WSACleanup();
        }
        catch (std::exception const& Error)
        {
            Phase(std::string("suite.exception ") + Error.what());
            std::cerr << "RPC harness setup/test failed: " << Error.what() << '\n';
            ::WSACleanup();
            return 1;
        }
        Phase("suite.completed failures=" + std::to_string(Failures));
        if (Failures) return 1;
        std::cout << "GuestFilesystem RPC transport/identity tests passed (mock manager only; no production broker authorization).\n";
        return 0;
    }

    // This is an ordinary-token RPC fixture, not a production decoder. Keep
    // its USER objects private instead of assuming that the elevated runner's
    // inherited desktop permits the test's unelevated primary token.
    class TestDesktop
    {
        HWINSTA Station = nullptr;
        HDESK Desktop = nullptr;
        std::wstring QualifiedName;
    public:
        TestDesktop()
        {
            struct FailedConstruction
            {
                HWINSTA& Station; HDESK& Desktop; bool Armed = true;
                ~FailedConstruction()
                {
                    if (!Armed) return;
                    if (Desktop) ::CloseDesktop(Desktop);
                    if (Station) ::CloseWindowStation(Station);
                }
            } Cleanup{Station, Desktop};
            auto Name = NewEndpoint();
            auto User = CurrentProcessSid();
            LocalSecurityDescriptor Security;
            auto Sddl = std::wstring(L"O:") + SidText(User.data()) +
                L"G:BUD:P(A;;GA;;;SY)(A;;GA;;;" + SidText(User.data()) + L")S:(ML;;NW;;;ME)";
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
                    &Security.Relative, nullptr))
                throw std::runtime_error("Cannot protect private RPC test desktop (Win32 " + std::to_string(::GetLastError()) + ")");
            SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), Security.Relative, FALSE};
            auto Previous = ::GetProcessWindowStation();
            auto PreviousDesktop = ::GetThreadDesktop(::GetCurrentThreadId());
            if (!Previous || !PreviousDesktop) throw std::runtime_error("Cannot retain RPC fixture USER context");
            struct RestoreUserContext
            {
                HWINSTA Station; HDESK Desktop; bool Restored = false;
                bool Restore() noexcept
                {
                    auto StationOk = ::SetProcessWindowStation(Station);
                    auto DesktopOk = ::GetThreadDesktop(::GetCurrentThreadId()) == Desktop || ::SetThreadDesktop(Desktop);
                    Restored = StationOk && DesktopOk;
                    return Restored;
                }
                ~RestoreUserContext() { if (!Restored) (void)Restore(); }
            } Context{Previous, PreviousDesktop};
            Station = ::CreateWindowStationW(Name.c_str(), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS | READ_CONTROL, &Attributes);
            if (!Station) throw std::runtime_error("Cannot create private RPC test station (Win32 " + std::to_string(::GetLastError()) + ")");
            if (!::SetProcessWindowStation(Station))
            {
                auto Error = ::GetLastError();
                throw std::runtime_error("Cannot select private RPC test station (Win32 " + std::to_string(Error) + ")");
            }
            Desktop = ::CreateDesktopW(L"Default", nullptr, nullptr, 0, 0x01ff | READ_CONTROL, &Attributes);
            auto Error = ::GetLastError();
            // The launcher is single-threaded and has not started RPC/Winsock.
            // Restore both associations before any child or server is started.
            if (!Context.Restore())
                throw std::runtime_error("Cannot restore RPC fixture USER context");
            if (!Desktop)
            {
                throw std::runtime_error("Cannot create private RPC test desktop (Win32 " + std::to_string(Error) + ")");
            }
            QualifiedName = Name + L"\\Default";
            Cleanup.Armed = false;
        }
        ~TestDesktop()
        {
            if (Desktop) ::CloseDesktop(Desktop);
            if (Station) ::CloseWindowStation(Station);
        }
        TestDesktop(TestDesktop const&) = delete;
        TestDesktop& operator=(TestDesktop const&) = delete;
        std::wstring const& Name() const noexcept { return QualifiedName; }
    };

    int LaunchRestrictedTestProcess()
    {
        Handle Primary;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Primary.Value))
            throw std::runtime_error("Cannot open RPC fixture primary token (Win32 " + std::to_string(::GetLastError()) + ")");
        // TokenLinkedToken can be an identification-only impersonation token on
        // elevated CI. Build the private LUA primary from our primary instead;
        // never attempt to promote or assign an identification linked token.
        BYTE Admin[SECURITY_MAX_SID_SIZE]{}; DWORD AdminBytes = sizeof(Admin);
        if (!::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &AdminBytes))
            throw std::runtime_error("Cannot create RPC fixture administrator SID");
        SID_AND_ATTRIBUTES DisabledAdmin{Admin, SE_GROUP_USE_FOR_DENY_ONLY};
        Handle Restricted;
        if (!::CreateRestrictedToken(Primary.Value, LUA_TOKEN, 1, &DisabledAdmin, 0, nullptr, 0, nullptr, &Restricted.Value))
            throw std::runtime_error("Cannot create RPC fixture LUA primary (Win32 " + std::to_string(::GetLastError()) + ")");
        auto Protected = ProtectOrdinaryFixtureToken(Restricted.Value);
        ::CloseHandle(Restricted.Value); Restricted.Value = Protected;
        Phase("launcher.private-token-and-default-DACL.prepared exact-user-and-SYSTEM-only");
        auto Medium = SidFromText(L"S-1-16-8192");
        TOKEN_MANDATORY_LABEL Label{{Medium.data(), SE_GROUP_INTEGRITY}};
        if (!::SetTokenInformation(Restricted.Value, TokenIntegrityLevel, &Label,
                static_cast<DWORD>(sizeof(Label) + Medium.size())))
            throw std::runtime_error("Cannot set private RPC fixture medium integrity (Win32 " + std::to_string(::GetLastError()) + ")");
        TOKEN_TYPE Type{}; TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
        if (!::GetTokenInformation(Restricted.Value, TokenType, &Type, sizeof(Type), &Bytes) || Type != TokenPrimary ||
            !::GetTokenInformation(Restricted.Value, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) || Elevation.TokenIsElevated)
            throw std::runtime_error("RPC fixture requires an actually unelevated primary token");
        ::GetTokenInformation(Restricted.Value, TokenRestrictedSids, nullptr, 0, &Bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(DWORD) || Bytes > 65536)
            throw std::runtime_error("Cannot size RPC fixture restriction set");
        std::vector<BYTE> Restrictions(Bytes);
        if (!::GetTokenInformation(Restricted.Value, TokenRestrictedSids, Restrictions.data(), Bytes, &Bytes) ||
            reinterpret_cast<TOKEN_GROUPS const*>(Restrictions.data())->GroupCount)
            throw std::runtime_error("RPC fixture ordinary primary must have no restricting SIDs");
        Handle Membership;
        BOOL IsAdmin = FALSE;
        if (!::DuplicateTokenEx(Restricted.Value, TOKEN_QUERY, nullptr, SecurityIdentification, TokenImpersonation, &Membership.Value) ||
            !::CheckTokenMembership(Membership.Value, Admin, &IsAdmin) || IsAdmin)
            throw std::runtime_error("RPC fixture primary must have no enabled administrator membership");
        std::cout << "RPC fixture: private LUA primary, elevation=0, restricting-SIDs=0, medium integrity.\n" << std::flush;
        Phase("launcher.private-desktop.begin");
        TestDesktop Desktop;
        Phase("launcher.private-desktop.ready");
        auto Exe = ExecutablePath();
        std::wstring Command = Quote(Exe) + L" --restricted-run";
        STARTUPINFOW Startup{}; Startup.cb = sizeof(Startup); Startup.dwFlags = STARTF_USESHOWWINDOW; Startup.wShowWindow = SW_HIDE;
        auto DesktopName = Desktop.Name(); Startup.lpDesktop = DesktopName.data();
        PROCESS_INFORMATION Child{};
        auto Created = ::CreateProcessAsUserW(Restricted.Value, Exe.c_str(), Command.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &Startup, &Child);
        if (!Created)
        {
            std::cout << "RPC fixture CreateProcessAsUser failed (Win32 " << ::GetLastError() << "); trying CreateProcessWithToken.\n" << std::flush;
            Created = ::CreateProcessWithTokenW(Restricted.Value, 0, Exe.c_str(), Command.data(), CREATE_NO_WINDOW,
                nullptr, nullptr, &Startup, &Child);
        }
        if (!Created)
        {
            throw std::runtime_error("Cannot launch private RPC fixture process (Win32 " + std::to_string(::GetLastError()) + ")");
        }
        std::cout << "RPC fixture launched isolated suite PID=" << Child.dwProcessId << " on its private desktop.\n" << std::flush;
        PublishChild(Child, "isolated-suite");
        Phase("launcher.suite.wait");
        auto Wait = ::WaitForSingleObject(Child.hProcess, 120000);
        Phase("launcher.suite.wait-result=" + std::to_string(Wait));
        DWORD ExitCode = 1;
        if (Wait != WAIT_OBJECT_0)
        {
            (void)::TerminateProcess(Child.hProcess, 0xE0000002);
            // Keep the private desktop alive until this exact process exits.
            // A termination request alone does not establish the terminal state.
            while (::WaitForSingleObject(Child.hProcess, 60000) != WAIT_OBJECT_0)
                std::cerr << "RPC fixture is waiting for isolated suite termination.\n" << std::flush;
        }
        else (void)::GetExitCodeProcess(Child.hProcess, &ExitCode);
        Phase("launcher.suite.exit=" + std::to_string(ExitCode));
        ::CloseHandle(Child.hThread); ::CloseHandle(Child.hProcess);
        if (Wait != WAIT_OBJECT_0)
        {
            std::cout << "FAIL: isolated standard-token test process timed out.\n";
            return 1;
        }
        if (ExitCode == 77)
        {
            std::cout << "SKIP: restricted token did not satisfy standard-token prerequisites.\n";
            return 77;
        }
        if (ExitCode != 0)
        {
            std::cout << "FAIL: isolated RPC test process returned " << ExitCode << ".\n";
            return static_cast<int>(ExitCode);
        }
        std::cout << "GuestFilesystem RPC transport/identity tests passed in an isolated standard-token process (mock manager only).\n";
        return 0;
    }
}

namespace
{
error_status_t ManageQuery(handle_t Binding, NBGFS_STATUS* Status)
{
    if (!Status) return RPC_S_INVALID_ARG;
    ++QueryCalls;
    if (RequireRestrictedQuery.load())
    {
        if (!ServerSawFactoryRestriction(Binding)) return RPC_S_ACCESS_DENIED;
        RestrictedQuerySeen=true;
    }
    auto Delay = SlowQueryMilliseconds.exchange(0);
    if (Delay)
    {
        SlowQueryFinished = false;
        ::Sleep(Delay);
        SlowQueryFinished = true;
    }
    *Status = MockStatus;
    return RPC_S_OK;
}

error_status_t ManageAcquire(handle_t Binding, NBGFS_EXPECTED_INSTANCE const* Expected, NBGFS_SOCKET_TICKET* Ticket)
{
    ++AcquireCalls;
    if (!Expected || !Ticket) return RPC_S_INVALID_ARG;
    try
    {
        Caller Identity(Binding);
        LastCallerPid = Identity.ProcessId();
        if (!Identity.IsUser(CurrentUserSid.data())) return RPC_S_ACCESS_DENIED;
        auto RequiredPid = ExpectedReceiverPid.load();
        if (RequiredPid && Identity.ProcessId() != RequiredPid) return RPC_S_ACCESS_DENIED;
        if (!SameInstance(*Expected, ExpectedInstance())) return RPC_S_ACCESS_DENIED;
        if (RequireRestricted.load())
        {
            try { Identity.RequireRestrictedDecoder(); }
            catch (...) { return RPC_S_ACCESS_DENIED; }
        }
        auto ProtocolTicket = NanaBox::SocketTransfer::ExportConnected(SourceSocket, Identity.ProcessHandle());
        *Ticket = {};
        Ticket->LeaseId = LeaseGuid;
        Ticket->Size = static_cast<unsigned long>(NanaBox::SocketTransfer::TicketSize);
        std::memcpy(Ticket->ProtocolInfo, ProtocolTicket.data(), ProtocolTicket.size());
        auto Fault = TicketFault.load();
        if (Fault == 1) --Ticket->Size;
        if (Fault == 2) Ticket->LeaseId = GUID{};
        return RPC_S_OK;
    }
    catch (...) { return RPC_S_ACCESS_DENIED; }
}

error_status_t ManageRelease(GUID const* LeaseId)
{
    if (!LeaseId || !::IsEqualGUID(*LeaseId, LeaseGuid)) return RPC_S_ACCESS_DENIED;
    ++ReleaseCalls;
    if (SourceSocket != INVALID_SOCKET) (void)::shutdown(SourceSocket, SD_BOTH);
    return RPC_S_OK;
}
}

extern "C" error_status_t NbgfsServer_Query(PRPC_ASYNC_STATE Async, handle_t Binding, NBGFS_STATUS* Status)
{
    auto Result = ManageQuery(Binding,Status);
    return ::RpcAsyncCompleteCall(Async, &Result);
}

extern "C" error_status_t NbgfsServer_Acquire(PRPC_ASYNC_STATE Async, handle_t Binding,
    NBGFS_EXPECTED_INSTANCE const* Expected, NBGFS_SOCKET_TICKET* Ticket)
{
    auto Result = ManageAcquire(Binding, Expected, Ticket);
    return ::RpcAsyncCompleteCall(Async, &Result);
}

extern "C" error_status_t NbgfsServer_Release(PRPC_ASYNC_STATE Async, handle_t, GUID const* LeaseId)
{
    auto Result = ManageRelease(LeaseId);
    return ::RpcAsyncCompleteCall(Async, &Result);
}

int wmain(int ArgumentCount, wchar_t** Arguments)
{
    ::SetErrorMode(::GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    Phase("main.entry argc=" + std::to_string(ArgumentCount) + " error-mode=" + std::to_string(::GetErrorMode()));
    if (ArgumentCount == 2 && std::wstring_view(Arguments[1]) == L"--exit") { Phase("exit-probe.entry"); return 0; }
    if (ArgumentCount == 3 && std::wstring_view(Arguments[1]) == L"--child") return ChildMain(Arguments[2]);
    if (ArgumentCount == 2 && std::wstring_view(Arguments[1]) == L"--restricted-run") return RunIntegrationSuite();
    if (ArgumentCount != 1) return 2;
    try { return HasStandardPrimaryToken() ? RunIntegrationSuite() : LaunchRestrictedTestProcess(); }
    catch (std::exception const& Error)
    {
        Phase(std::string("launcher.exception ") + Error.what());
        std::cerr << "RPC fixture launch failed: " << Error.what() << '\n';
        return 1;
    }
}
