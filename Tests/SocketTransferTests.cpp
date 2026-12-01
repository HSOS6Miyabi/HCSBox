#include "SocketTransfer.h"
#include "GuestFilesystemRpcPeer.h"
#include <sddl.h>
#include <algorithm>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace
{
    int Failures = 0;
    int Checks = 0;
    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    template<class Action>
    void RejectsSocketError(Action&& Operation, int Expected, char const* Name)
    {
        try { Operation(); Check(false, Name); }
        catch (NanaBox::SocketTransfer::Error const& Error) { Check(Error.Code == Expected, Name); }
        catch (...) { Check(false, Name); }
    }

    template<class Action>
    void RejectsImport(Action&& Operation, char const* Name)
    {
        RejectsSocketError(std::forward<Action>(Operation), WSAEINVAL, Name);
    }

    struct ConnectedPair
    {
        NanaBox::SocketTransfer::Socket Client;
        NanaBox::SocketTransfer::Socket Server;
    };

    ConnectedPair MakeConnectedPair()
    {
        using NanaBox::SocketTransfer::Socket;
        Socket Listener(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (Listener.Get() == INVALID_SOCKET) throw std::runtime_error("Cannot create loopback listener");
        sockaddr_in Address{};
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Address.sin_port = 0;
        if (::bind(Listener.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR ||
            ::listen(Listener.Get(), 1) == SOCKET_ERROR)
            throw std::runtime_error("Cannot bind loopback listener");
        int Length = sizeof(Address);
        if (::getsockname(Listener.Get(), reinterpret_cast<sockaddr*>(&Address), &Length) == SOCKET_ERROR)
            throw std::runtime_error("Cannot query loopback listener");
        Socket Client(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (Client.Get() == INVALID_SOCKET ||
            ::connect(Client.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR)
            throw std::runtime_error("Cannot connect loopback client");
        Socket Server(::accept(Listener.Get(), nullptr, nullptr));
        if (Server.Get() == INVALID_SOCKET) throw std::runtime_error("Cannot accept loopback client");
        return { std::move(Client), std::move(Server) };
    }

    PSID ParseSid(wchar_t const* Text)
    {
        PSID Sid = nullptr;
        if (!::ConvertStringSidToSidW(Text, &Sid)) throw std::runtime_error("Cannot construct token SID fixture");
        return Sid;
    }

    void TestDecoderTokenValidation()
    {
        HANDLE Source = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY, &Source))
            throw std::runtime_error("Cannot open source token for decoder validation");
        struct HandleGuard { HANDLE Value; ~HandleGuard() { if (Value) ::CloseHandle(Value); } } SourceGuard{ Source };

        bool UnrestrictedRejected = false;
        try { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Source); }
        catch (NanaBox::GuestFilesystemRpc::Error const& Error)
        {
            UnrestrictedRejected = Error.Code == ERROR_ACCESS_DENIED;
        }
        Check(UnrestrictedRejected, "unrestricted source token is rejected as a decoder");

        PSID BuiltinAdmins = ParseSid(L"S-1-5-32-544");
        PSID HyperVAdmins = ParseSid(L"S-1-5-32-578");
        PSID BuiltinUsers = ParseSid(L"S-1-5-32-545");
        PSID World = ParseSid(L"S-1-1-0");
        struct SidGuard { PSID Value; ~SidGuard() { if (Value) ::LocalFree(Value); } } SidGuards[] = {
            { BuiltinAdmins }, { HyperVAdmins }, { BuiltinUsers }, { World }
        };
        SID_AND_ATTRIBUTES Disabled[] = {
            { BuiltinAdmins, SE_GROUP_USE_FOR_DENY_ONLY },
            { HyperVAdmins, SE_GROUP_USE_FOR_DENY_ONLY },
        };
        // These diagnostics contain token attributes and Win32 status only.
        // Query independently so a failed elevation query cannot hide the type.
        struct FixtureState { DWORD Elevated; TOKEN_TYPE Type; };
        auto InspectFixtureToken = [](HANDLE Token, char const* Stage)
        {
            TOKEN_ELEVATION Elevation{}; TOKEN_TYPE Type{}; TOKEN_ELEVATION_TYPE ElevationType{}; DWORD Bytes = 0;
            auto ElevationOk = ::GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Bytes);
            auto ElevationError = ElevationOk ? ERROR_SUCCESS : ::GetLastError();
            auto TypeOk = ::GetTokenInformation(Token, TokenType, &Type, sizeof(Type), &Bytes);
            auto TypeError = TypeOk ? ERROR_SUCCESS : ::GetLastError();
            auto ElevationTypeOk = ::GetTokenInformation(Token, TokenElevationType, &ElevationType, sizeof(ElevationType), &Bytes);
            auto ElevationTypeError = ElevationTypeOk ? ERROR_SUCCESS : ::GetLastError();
            std::cout << "Decoder fixture " << Stage << ": elevation=" << Elevation.TokenIsElevated
                << " (query=" << ElevationError << "), type=" << static_cast<DWORD>(Type)
                << " (query=" << TypeError << "), elevation-type=" << static_cast<DWORD>(ElevationType)
                << " (query=" << ElevationTypeError << ").\n";
            if (!ElevationOk || !TypeOk || !ElevationTypeOk)
                throw std::runtime_error("Unsupported decoder fixture: token attribute query failed; see numeric diagnostics");
            return FixtureState{ Elevation.TokenIsElevated, Type };
        };
        auto SourceState = InspectFixtureToken(Source, "process source");
        HANDLE FixtureBase = Source;
        HandleGuard LimitedGuard{ nullptr }, PrimaryGuard{ nullptr };
        if (SourceState.Elevated)
        {
            TOKEN_LINKED_TOKEN Linked{}; DWORD TokenBytes = 0; bool UsedLinked = false;
            if (::GetTokenInformation(Source, TokenLinkedToken, &Linked, sizeof(Linked), &TokenBytes) && Linked.LinkedToken)
            {
                LimitedGuard.Value = Linked.LinkedToken; UsedLinked = true;
                (void)InspectFixtureToken(LimitedGuard.Value, "linked source");
            }
            else
            {
                std::cout << "Decoder fixture linked source unavailable (Win32 " << ::GetLastError() << "); creating private LUA source.\n";
                if (!::CreateRestrictedToken(Source, LUA_TOKEN, ARRAYSIZE(Disabled), Disabled,
                        0, nullptr, 0, nullptr, &LimitedGuard.Value))
                    throw std::runtime_error("Unsupported decoder fixture: CreateRestrictedToken LUA failed (Win32 " +
                        std::to_string(::GetLastError()) + ")");
                (void)InspectFixtureToken(LimitedGuard.Value, "LUA source");
            }
            auto DuplicatePrivatePrimary = [&](HANDLE Candidate)
            {
                TOKEN_TYPE Type{}; DWORD Bytes = 0;
                if (!::GetTokenInformation(Candidate, TokenType, &Type, sizeof(Type), &Bytes))
                    throw std::runtime_error("Unsupported decoder fixture: duplication source type query failed (Win32 " +
                        std::to_string(::GetLastError()) + ")");
                // Never request a higher impersonation level than the source.
                // Primary sources have no TokenImpersonationLevel to query.
                SECURITY_IMPERSONATION_LEVEL Level = SecurityAnonymous;
                if (Type == TokenImpersonation &&
                    !::GetTokenInformation(Candidate, TokenImpersonationLevel, &Level, sizeof(Level), &Bytes))
                    throw std::runtime_error("Unsupported decoder fixture: source impersonation level query failed (Win32 " +
                        std::to_string(::GetLastError()) + ")");
                std::cout << "Decoder fixture duplication: source-type=" << static_cast<DWORD>(Type)
                    << ", requested-level=" << static_cast<DWORD>(Level) << ".\n";
                if (::DuplicateTokenEx(Candidate, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT,
                        nullptr, Level, TokenPrimary, &PrimaryGuard.Value)) return true;
                auto Error = ::GetLastError();
                std::cout << "Decoder fixture primary duplication failed (Win32 " << Error << ").\n";
                return false;
            };
            if (!DuplicatePrivatePrimary(LimitedGuard.Value))
            {
                if (!UsedLinked)
                    throw std::runtime_error("Unsupported decoder fixture: private LUA primary duplication failed; see diagnostics");
                // An identification-only linked token may not be convertible to
                // primary even when its original level is preserved. Start the
                // fallback from the original primary, never from that linked token.
                ::CloseHandle(LimitedGuard.Value); LimitedGuard.Value = nullptr;
                std::cout << "Decoder fixture linked source cannot provide a primary; creating private LUA source.\n";
                if (!::CreateRestrictedToken(Source, LUA_TOKEN, ARRAYSIZE(Disabled), Disabled,
                        0, nullptr, 0, nullptr, &LimitedGuard.Value))
                    throw std::runtime_error("Unsupported decoder fixture: fallback LUA creation failed (Win32 " +
                        std::to_string(::GetLastError()) + ")");
                (void)InspectFixtureToken(LimitedGuard.Value, "fallback LUA source");
                if (!DuplicatePrivatePrimary(LimitedGuard.Value))
                    throw std::runtime_error("Unsupported decoder fixture: fallback LUA primary duplication failed; see diagnostics");
            }
            FixtureBase = PrimaryGuard.Value;
            auto PrivateState = InspectFixtureToken(FixtureBase, "private primary");
            if (PrivateState.Elevated)
            {
                // Only this unassigned private duplicate is modified. Low IL is
                // not proof of unelevation: query TokenElevation again below.
                PSID Low = ParseSid(L"S-1-16-4096");
                SidGuard LowGuard{ Low };
                TOKEN_MANDATORY_LABEL Label{{ Low, SE_GROUP_INTEGRITY }};
                if (!::SetTokenInformation(FixtureBase, TokenIntegrityLevel, &Label,
                        static_cast<DWORD>(sizeof(Label)) + ::GetLengthSid(Low)))
                    throw std::runtime_error("Unsupported decoder fixture: private low integrity assignment failed (Win32 " +
                        std::to_string(::GetLastError()) + ")");
                (void)InspectFixtureToken(FixtureBase, "private primary after low integrity");
            }
        }
        auto SelectedState = InspectFixtureToken(FixtureBase, "selected base");
        if (SelectedState.Elevated || SelectedState.Type != TokenPrimary)
            throw std::runtime_error("Unsupported decoder fixture: Windows did not produce an actually unelevated primary token");
        // An existing restriction set would be intersected with each fixture's
        // SIDs, obscuring which restriction the negative cases actually test.
        DWORD RestrictionBytes = 0;
        ::GetTokenInformation(FixtureBase, TokenRestrictedSids, nullptr, 0, &RestrictionBytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || RestrictionBytes < sizeof(DWORD) || RestrictionBytes > 65536)
            throw std::runtime_error("Cannot size decoder fixture source restrictions");
        std::vector<BYTE> ExistingRestrictions(RestrictionBytes);
        if (!::GetTokenInformation(FixtureBase, TokenRestrictedSids, ExistingRestrictions.data(), RestrictionBytes, &RestrictionBytes) ||
            reinterpret_cast<TOKEN_GROUPS const*>(ExistingRestrictions.data())->GroupCount != 0)
            throw std::runtime_error("Decoder fixtures require a source without restricting SIDs");
        auto Startup = const_cast<BYTE*>(NanaBox::GuestFilesystemRpc::WinFspStartupRestriction().data());
        // The production contract includes the narrow WinFsp startup capability.
        // Keep the former two-SID fixture as a negative case: BU+Everyone alone
        // must not become accepted when this positive fixture is updated.
        SID_AND_ATTRIBUTES MissingStartup[] = {
            { BuiltinUsers, 0 },
            { World, 0 },
        };
        SID_AND_ATTRIBUTES UnexpectedRestriction[] = {
            { BuiltinUsers, 0 },
            { World, 0 },
            { HyperVAdmins, 0 },
        };
        auto RejectRestrictionSet = [&](DWORD Count, SID_AND_ATTRIBUTES* Sids, char const* Name)
        {
            HANDLE Rejected = nullptr;
            if (!::CreateRestrictedToken(FixtureBase, DISABLE_MAX_PRIVILEGE,
                    ARRAYSIZE(Disabled), Disabled, 0, nullptr, Count, Sids, &Rejected))
                throw std::runtime_error("Cannot create negative decoder token fixture");
            HandleGuard RejectedGuard{ Rejected };
            TOKEN_ELEVATION RejectedElevation{}; DWORD RejectedBytes = 0;
            if (!::GetTokenInformation(Rejected, TokenElevation, &RejectedElevation, sizeof(RejectedElevation), &RejectedBytes) ||
                RejectedElevation.TokenIsElevated)
                throw std::runtime_error("Negative decoder fixture unexpectedly retains elevation");
            bool Denied = false;
            try { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Rejected); }
            catch (NanaBox::GuestFilesystemRpc::Error const& Error)
            {
                Denied = Error.Code == ERROR_ACCESS_DENIED;
            }
            Check(Denied, Name);
        };
        RejectRestrictionSet(ARRAYSIZE(MissingStartup), MissingStartup,
            "restricted decoder missing the WinFsp startup restriction is rejected");
        RejectRestrictionSet(ARRAYSIZE(UnexpectedRestriction), UnexpectedRestriction,
            "restricted decoder with an unexpected SID in place of the startup restriction is rejected");
        SID_AND_ATTRIBUTES Restricting[] = {
            { BuiltinUsers, 0 },
            { World, 0 },
            { Startup, 0 },
        };
        HANDLE Decoder = nullptr;
        if (!::CreateRestrictedToken(FixtureBase, DISABLE_MAX_PRIVILEGE,
                ARRAYSIZE(Disabled), Disabled, 0, nullptr, ARRAYSIZE(Restricting), Restricting, &Decoder))
            throw std::runtime_error("Cannot create restricted decoder token fixture");
        HandleGuard DecoderGuard{ Decoder };
        bool RestrictedAccepted = false;
        try
        {
            NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder);
            RestrictedAccepted = true;
        }
        catch (NanaBox::GuestFilesystemRpc::Error const& Error)
        {
            std::cerr << "Restricted decoder validation returned Win32 " << Error.Code << ": " << Error.what() << ".\n";
        }
        Check(RestrictedAccepted, "restricted token with BU+Everyone+WinFsp startup, deny-only admin groups, and unnecessary privileges removed is accepted");
    }

}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 2 && wcscmp(argv[1], L"--exit-now") == 0) return 0;
    try
    {
        WSADATA Winsock{};
        if (::WSAStartup(MAKEWORD(2, 2), &Winsock) != 0) throw std::runtime_error("WSAStartup failed");
        struct WinsockCleanup { ~WinsockCleanup() { ::WSACleanup(); } } Cleanup;

        using namespace NanaBox::SocketTransfer;
        static_assert(sizeof(Ticket) == 628, "Socket ticket ABI must remain 628 bytes");
        Check(sizeof(Ticket) == 628, "socket ticket ABI is 628 bytes");
        TestDecoderTokenValidation();

        Socket Unconnected(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (Unconnected.Get() == INVALID_SOCKET) throw std::runtime_error("Cannot create unconnected socket");
        RejectsSocketError([&] { (void)ExportConnected(Unconnected.Get(), ::GetCurrentProcess()); }, WSAENOTCONN,
            "unconnected socket export is rejected");

        auto Pair = MakeConnectedPair();
        HANDLE ValidProcess = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, ::GetCurrentProcessId());
        if (!ValidProcess) throw std::runtime_error("Cannot open this test process for receiver pinning");
        struct HandleCleanup { HANDLE Value; ~HandleCleanup() { if (Value) ::CloseHandle(Value); } } ValidProcessCleanup{ValidProcess};

        struct WrongHandleCase { HANDLE Value; char const* Name; };
        WrongHandleCase const WrongHandles[] = {
            { nullptr, "null handle is rejected as a receiver" },
            { reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)), "invalid pointer handle is rejected as a receiver" },
            { ::GetCurrentThread(), "thread pseudo-handle is rejected as a receiver" },
        };
        for (auto const& Wrong : WrongHandles)
            RejectsSocketError([&] { (void)ExportConnected(Pair.Client.Get(), Wrong.Value); }, WSAEINVAL, Wrong.Name);

        HANDLE Event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!Event) throw std::runtime_error("Cannot create wrong-type receiver fixture");
        RejectsSocketError([&] { (void)ExportConnected(Pair.Client.Get(), Event); }, WSAEINVAL,
            "event handle is rejected as a receiver process");
        ::CloseHandle(Event);

        STARTUPINFOW Startup{};
        Startup.cb = sizeof(Startup);
        PROCESS_INFORMATION DeadProcess{};
        std::wstring Command = L"\"" + std::wstring(argv[0]) + L"\" --exit-now";
        if (!::CreateProcessW(argv[0], Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                nullptr, nullptr, &Startup, &DeadProcess))
            throw std::runtime_error("Cannot create dead receiver fixture");
        ::CloseHandle(DeadProcess.hThread);
        if (::WaitForSingleObject(DeadProcess.hProcess, 5000) != WAIT_OBJECT_0)
        {
            ::TerminateProcess(DeadProcess.hProcess, 91);
            ::CloseHandle(DeadProcess.hProcess);
            throw std::runtime_error("Dead receiver fixture did not exit in time");
        }
        RejectsSocketError([&] { (void)ExportConnected(Pair.Client.Get(), DeadProcess.hProcess); }, WSAEINVAL,
            "signaled dead receiver process is rejected");
        ::CloseHandle(DeadProcess.hProcess);

        // GetCurrentProcess is a legitimate pseudo process handle. The generic
        // socket layer may duplicate to self; RPC policy separately rejects self.
        Ticket Valid = ExportConnected(Pair.Client.Get(), ::GetCurrentProcess());
        Socket Imported = ImportConnected(Valid, AF_INET, IPPROTO_TCP);
        Check(Imported.Get() != INVALID_SOCKET, "valid self-targeted connected socket ticket imports");

        auto RejectTicketMutation = [&](char const* Name, auto Mutate)
        {
            Ticket Changed = Valid;
            WSAPROTOCOL_INFOW Info{};
            std::memcpy(&Info, Changed.data(), sizeof(Info));
            Mutate(Info);
            std::memcpy(Changed.data(), &Info, sizeof(Info));
            RejectsImport([&] { (void)ImportConnected(Changed, AF_INET, IPPROTO_TCP); }, Name);
        };
        RejectTicketMutation("mismatched address family is rejected", [](WSAPROTOCOL_INFOW& Info) { Info.iAddressFamily = AF_INET6; });
        RejectTicketMutation("mismatched socket type is rejected", [](WSAPROTOCOL_INFOW& Info) { Info.iSocketType = SOCK_DGRAM; });
        RejectTicketMutation("mismatched protocol is rejected", [](WSAPROTOCOL_INFOW& Info) { Info.iProtocol = IPPROTO_UDP; });
        RejectTicketMutation("nonzero protocol offset is rejected", [](WSAPROTOCOL_INFOW& Info) { Info.iProtocolMaxOffset = 1; });
        RejectTicketMutation("unterminated protocol name is rejected", [](WSAPROTOCOL_INFOW& Info)
        {
            std::fill(std::begin(Info.szProtocol), std::end(Info.szProtocol), L'X');
        });
        Ticket Empty{};
        RejectsImport([&] { (void)ImportConnected(Empty, AF_INET, IPPROTO_TCP); }, "zeroed ticket is rejected");

        auto OwnershipPair = MakeConnectedPair();
        SOCKET Original = OwnershipPair.Client.Get();
        Socket Moved(std::move(OwnershipPair.Client));
        Check(OwnershipPair.Client.Get() == INVALID_SOCKET && Moved.Get() == Original,
            "move transfers ownership without invalidating the socket");
        SOCKET Released = Moved.Release();
        Check(Moved.Get() == INVALID_SOCKET && Released == Original,
            "release transfers ownership without closing the socket");
        int SocketType = 0; int SocketTypeLength = sizeof(SocketType);
        Check(::getsockopt(Released, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&SocketType), &SocketTypeLength) == 0,
            "released socket remains open");
        Check(::closesocket(Released) == 0, "released socket closes once under caller ownership");
        Check(::getsockopt(OwnershipPair.Server.Get(), SOL_SOCKET, SO_TYPE,
                reinterpret_cast<char*>(&SocketType), &SocketTypeLength) == 0,
            "closing one transferred endpoint leaves its peer endpoint open");

        Socket AssignedSource(OwnershipPair.Server.Release());
        Socket AssignedDestination(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (AssignedDestination.Get() == INVALID_SOCKET) throw std::runtime_error("Cannot create move-assignment destination");
        SOCKET Replaced = AssignedDestination.Get();
        SOCKET Transferred = AssignedSource.Get();
        AssignedDestination = std::move(AssignedSource);
        Check(AssignedSource.Get() == INVALID_SOCKET && AssignedDestination.Get() == Transferred,
            "move assignment transfers source ownership");
        int ProbeLength = sizeof(SocketType);
        Check(::getsockopt(Replaced, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&SocketType), &ProbeLength) == SOCKET_ERROR,
            "move assignment closes the prior destination exactly once");
        Check(::getsockopt(AssignedDestination.Get(), SOL_SOCKET, SO_TYPE,
                reinterpret_cast<char*>(&SocketType), &ProbeLength) == 0,
            "move assignment keeps transferred socket open");

        bool PeerRejected = false;
        try { NanaBox::GuestFilesystemRpc::Caller NoRpcCall(nullptr); }
        catch (NanaBox::GuestFilesystemRpc::Error const& Error)
        {
            PeerRejected = Error.Code == ERROR_ACCESS_DENIED;
        }
        Check(PeerRejected, "RPC peer without a current authenticated RPC call is rejected");

        if (Failures)
        {
            std::cerr << Failures << " checks failed\n";
            return 1;
        }
        std::cout << Checks << " checks passed. Socket tickets were not logged.\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << "\n";
        return 2;
    }
}
