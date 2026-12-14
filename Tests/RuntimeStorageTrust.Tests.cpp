#define NOMINMAX
#include "RuntimeStorageTrust.h"
#include <aclapi.h>
#include <objbase.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    int Checks = 0;
    int Failures = 0;
    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value && Value != INVALID_HANDLE_VALUE) ::CloseHandle(Value); }
    };
    struct LocalMemory
    {
        void* Value = nullptr;
        ~LocalMemory() { if (Value) ::LocalFree(Value); }
    };

    struct UserFixtureSecurity
    {
        std::vector<BYTE> UserInformation;
        LocalMemory Acl;
        SECURITY_DESCRIPTOR Descriptor{};
        SECURITY_ATTRIBUTES Attributes{};
        PSID User = nullptr;

        UserFixtureSecurity()
        {
            Handle Token;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token.Value))
                throw std::runtime_error("Cannot open fixture user token");
            DWORD Size = 0;
            if (::GetTokenInformation(Token.Value, TokenUser, nullptr, 0, &Size) ||
                ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !Size)
                throw std::runtime_error("Cannot size fixture user information");
            UserInformation.resize(Size);
            if (!::GetTokenInformation(Token.Value, TokenUser, UserInformation.data(), Size, &Size))
                throw std::runtime_error("Cannot read fixture user information");
            User = reinterpret_cast<TOKEN_USER*>(UserInformation.data())->User.Sid;
            if (!::IsValidSid(User) || ::IsWellKnownSid(User, WinLocalSystemSid) ||
                ::IsWellKnownSid(User, WinBuiltinAdministratorsSid))
                throw std::runtime_error("User-owned fixture requires an ordinary user SID");

            // Elevated tokens may default new objects to Administrators ownership.
            // Specify TokenUser explicitly instead of depending on host defaults.
            EXPLICIT_ACCESSW Access{};
            Access.grfAccessPermissions = FILE_ALL_ACCESS;
            Access.grfAccessMode = SET_ACCESS;
            Access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
            Access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
            Access.Trustee.TrusteeType = TRUSTEE_IS_USER;
            Access.Trustee.ptstrName = static_cast<LPWSTR>(User);
            if (::SetEntriesInAclW(1, &Access, nullptr, reinterpret_cast<PACL*>(&Acl.Value)) != ERROR_SUCCESS ||
                !::InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
                !::SetSecurityDescriptorOwner(&Descriptor, User, FALSE) ||
                !::SetSecurityDescriptorDacl(&Descriptor, TRUE, static_cast<PACL>(Acl.Value), FALSE) ||
                !::SetSecurityDescriptorControl(&Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
                throw std::runtime_error("Cannot initialize private user fixture security");
            Attributes.nLength = static_cast<DWORD>(sizeof(Attributes));
            Attributes.lpSecurityDescriptor = &Descriptor;
        }
    };

    std::wstring NewFixturePath(SECURITY_ATTRIBUTES* Security)
    {
        wchar_t Temporary[MAX_PATH + 1]{};
        auto Length = ::GetTempPathW(ARRAYSIZE(Temporary), Temporary);
        if (!Length || Length >= ARRAYSIZE(Temporary)) throw std::runtime_error("Cannot locate test temporary directory");
        GUID Id{}; wchar_t Text[39]{};
        if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
            throw std::runtime_error("Cannot allocate unique storage fixture name");
        std::wstring Root(Temporary, Length);
        Root += L"NanaBox.RuntimeStorageTrustTest.";
        Root += Text;
        if (!::CreateDirectoryW(Root.c_str(), Security)) throw std::runtime_error("Cannot create private user fixture directory");
        return Root + L"\\metadata.txt";
    }

    void EnsureUserOwnedAndNonReparse(std::wstring const& Path, PSID ExpectedOwner)
    {
        NanaBox::RuntimeStorage::CheckNoReparse(Path);
        PSID Owner = nullptr; PACL Acl = nullptr; LocalMemory Security;
        auto Result = ::GetNamedSecurityInfoW(const_cast<wchar_t*>(Path.c_str()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &Owner, nullptr, &Acl, nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&Security.Value));
        if (Result != ERROR_SUCCESS || !Owner || !::IsValidSid(Owner))
            throw std::runtime_error("Cannot inspect user fixture owner");
        if (!::EqualSid(Owner, ExpectedOwner) || ::IsWellKnownSid(Owner, WinLocalSystemSid) ||
            ::IsWellKnownSid(Owner, WinBuiltinAdministratorsSid))
            throw std::runtime_error("Temporary fixture did not retain its explicit user owner");
        SECURITY_DESCRIPTOR_CONTROL Control{}; DWORD Revision = 0;
        void* Ace = nullptr;
        if (!::GetSecurityDescriptorControl(Security.Value, &Control, &Revision) ||
            !(Control & SE_DACL_PROTECTED) || !Acl || Acl->AceCount != 1 || !::GetAce(Acl, 0, &Ace))
            throw std::runtime_error("Temporary fixture did not retain its private protected ACL");
        auto Allowed = static_cast<ACCESS_ALLOWED_ACE*>(Ace);
        if (Allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || Allowed->Mask != FILE_ALL_ACCESS ||
            !::EqualSid(&Allowed->SidStart, ExpectedOwner))
            throw std::runtime_error("Temporary fixture ACL differs from its explicit user-only grant");
    }

    template<class Action>
    bool ReturnsHresult(HRESULT Expected, Action&& Operation)
    {
        try { Operation(); }
        catch (winrt::hresult_error const& Error) { return static_cast<HRESULT>(Error.code()) == Expected; }
        catch (...) { return false; }
        return false;
    }

    void TestUserOwnedStorage()
    {
        UserFixtureSecurity Security;
        auto Path = NewFixturePath(&Security.Attributes);
        auto Root = std::filesystem::path(Path).parent_path();
        struct Cleanup { std::filesystem::path Root; ~Cleanup() { std::error_code Error; std::filesystem::remove_all(Root, Error); } } Remove{Root};
        EnsureUserOwnedAndNonReparse(Root.native(), Security.User);
        Handle File{::CreateFileW(Path.c_str(), GENERIC_WRITE, 0, &Security.Attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (File.Value == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create synthetic metadata file");
        constexpr char Content[] = "synthetic-runtime-storage-test";
        DWORD Written = 0;
        if (!::WriteFile(File.Value, Content, static_cast<DWORD>(sizeof(Content) - 1), &Written, nullptr) ||
            Written != sizeof(Content) - 1) throw std::runtime_error("Cannot write synthetic metadata file");
        auto RawFile = File.Value;
        if (!::CloseHandle(RawFile)) throw std::runtime_error("Cannot close synthetic metadata file");
        File.Value = nullptr;
        EnsureUserOwnedAndNonReparse(Path, Security.User);
        {
            auto Guard = NanaBox::RuntimeStorage::RequireProtectedStorage(Path);
            Check(Guard.get() && Guard.get() != INVALID_HANDLE_VALUE,
                "ordinary user-owned file passes storage identity validation");
        }
        Check(NanaBox::RuntimeStorage::ReadProtectedText(Path) == Content,
            "ordinary user-owned file is read through Windows access checks");
        Check(ReturnsHresult(E_INVALIDARG, [&] {
            (void)NanaBox::RuntimeStorage::ReadProtectedText(Path, static_cast<DWORD>(sizeof(Content) - 2));
        }), "metadata exceeding the read limit is rejected");
        auto Link = Root / L"metadata-link.txt";
        if (!::CreateHardLinkW(Link.c_str(), Path.c_str(), nullptr))
            throw std::runtime_error("Cannot create isolated hard-link fixture");
        Check(ReturnsHresult(E_ACCESSDENIED, [&] {
            (void)NanaBox::RuntimeStorage::RequireProtectedStorage(Path);
        }), "storage validation rejects a file with multiple hard links");
        Check(ReturnsHresult(E_ACCESSDENIED, [&] {
            (void)NanaBox::RuntimeStorage::ReadProtectedText(Link);
        }), "protected text reader rejects the hard-link alias");
    }
}

int wmain()
{
    try
    {
        TestUserOwnedStorage();
        if (Failures)
        {
            std::cerr << Failures << " of " << Checks << " checks failed.\n";
            return 1;
        }
        std::cout << Checks << " RuntimeStorageTrust checks passed.\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << "\n";
        return 2;
    }
}
