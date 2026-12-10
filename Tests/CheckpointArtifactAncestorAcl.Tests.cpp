#include "CheckpointArtifactAncestorAcl.h"
#include "RuntimeStorageTrust.h"

#include <sddl.h>
#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
struct LocalSid
{
    PSID Value = nullptr;
    explicit LocalSid(wchar_t const* Text)
    {
        if (!::ConvertStringSidToSidW(Text, &Value))
            throw std::runtime_error("ConvertStringSidToSidW failed");
    }
    ~LocalSid() { if (Value) ::LocalFree(Value); }
    LocalSid(LocalSid const&) = delete;
    LocalSid& operator=(LocalSid const&) = delete;
};

struct AclFixture
{
    std::array<BYTE, 4096> Storage{};
    PACL Value = reinterpret_cast<PACL>(Storage.data());
    AclFixture()
    {
        if (!::InitializeAcl(Value, static_cast<DWORD>(Storage.size()), ACL_REVISION))
            throw std::runtime_error("InitializeAcl failed");
    }
    void Allow(PSID Sid, DWORD Mask, BYTE Flags = 0)
    {
        if (!::AddAccessAllowedAceEx(Value, ACL_REVISION, Flags, Mask, Sid))
            throw std::runtime_error("AddAccessAllowedAceEx failed");
    }
};

int Checks = 0;
int Failures = 0;

template<class F> struct ScopeExit
{
    F Function;
    ~ScopeExit() { Function(); }
};

void Check(bool Condition, char const* Label)
{
    ++Checks;
    std::cout << (Condition ? "PASS " : "FAIL ") << Label << '\n';
    if (!Condition) ++Failures;
}

bool Accepts(PACL Acl, bool CreatingLeaf, bool DirectParent, PSID Installer)
{
    try
    {
        NanaBox::CheckpointArtifacts::RequireAncestorAclSafe(Acl, CreatingLeaf, DirectParent, Installer);
        return true;
    }
    catch (winrt::hresult_error const&)
    {
        return false;
    }
}

std::wstring CurrentUserSidText()
{
    HANDLE Token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token))
        throw std::runtime_error("OpenProcessToken failed");
    auto Close = ScopeExit{[&]() { ::CloseHandle(Token); }};
    DWORD Size = 0;
    (void)::GetTokenInformation(Token, TokenUser, nullptr, 0, &Size);
    if (!Size) throw std::runtime_error("GetTokenInformation size failed");
    std::vector<BYTE> Buffer(Size);
    if (!::GetTokenInformation(Token, TokenUser, Buffer.data(), Size, &Size))
        throw std::runtime_error("GetTokenInformation failed");
    LPWSTR Text = nullptr;
    if (!::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(Buffer.data())->User.Sid, &Text))
        throw std::runtime_error("ConvertSidToStringSidW failed");
    std::wstring Result(Text);
    ::LocalFree(Text);
    return Result;
}

void SetUserAcl(std::wstring const& Path, std::wstring const& SidText, bool Inheritable)
{
    auto Sddl = std::wstring(L"D:P(A;") + (Inheritable ? L"OICI" : L"") + L";GA;;;" + SidText + L")";
    PSECURITY_DESCRIPTOR Descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
                                                                 &Descriptor, nullptr))
        throw std::runtime_error("ConvertStringSecurityDescriptorToSecurityDescriptorW failed");
    auto Free = ScopeExit{[&]() { ::LocalFree(Descriptor); }};
    BOOL Present = FALSE, Defaulted = FALSE;
    PACL Acl = nullptr;
    if (!::GetSecurityDescriptorDacl(Descriptor, &Present, &Acl, &Defaulted) || !Present || !Acl)
        throw std::runtime_error("GetSecurityDescriptorDacl failed");
    auto Status = ::SetNamedSecurityInfoW(const_cast<PWSTR>(Path.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Acl, nullptr);
    if (Status != ERROR_SUCCESS) throw std::runtime_error("SetNamedSecurityInfoW failed");
}

bool HasUserAce(std::wstring const& Path, PSID UserSid, bool RequireInherited)
{
    PACL Acl = nullptr;
    PSECURITY_DESCRIPTOR Descriptor = nullptr;
    auto Status = ::GetNamedSecurityInfoW(const_cast<PWSTR>(Path.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION, nullptr, nullptr, &Acl, nullptr, &Descriptor);
    if (Status != ERROR_SUCCESS) throw std::runtime_error("GetNamedSecurityInfoW failed");
    auto Free = ScopeExit{[&]() { ::LocalFree(Descriptor); }};
    for (DWORD Index = 0; Acl && Index < Acl->AceCount; ++Index)
    {
        void* RawAce = nullptr;
        if (!::GetAce(Acl, Index, &RawAce)) throw std::runtime_error("GetAce failed");
        auto Header = static_cast<ACE_HEADER*>(RawAce);
        if (Header->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
        auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(RawAce);
        auto Sid = reinterpret_cast<PSID>(&Ace->SidStart);
        if (::EqualSid(Sid, UserSid) && (!RequireInherited || (Header->AceFlags & INHERITED_ACE))) return true;
    }
    return false;
}

void CheckRuntimeStorageLocalAcls()
{
    auto SidText = CurrentUserSidText();
    LocalSid User(SidText.c_str());
    wchar_t Temp[MAX_PATH]{};
    auto Length = ::GetTempPathW(MAX_PATH, Temp);
    if (!Length || Length >= MAX_PATH) throw std::runtime_error("GetTempPathW failed");
    wchar_t TempFile[MAX_PATH]{};
    if (!::GetTempFileNameW(Temp, L"NACL", 0, TempFile)) throw std::runtime_error("GetTempFileNameW failed");
    std::filesystem::path Root(TempFile);
    if (!::DeleteFileW(TempFile) || !::CreateDirectoryW(Root.c_str(), nullptr))
        throw std::runtime_error("Could not create isolated ACL fixture directory");
    auto Cleanup = ScopeExit{[&]() { std::error_code Error; std::filesystem::remove_all(Root, Error); }};

    SetUserAcl(Root.wstring(), SidText, false);
    Check(HasUserAce(Root.wstring(), User.Value, false), "temporary directory has an explicit current-user ACE");
    try
    {
        auto Pin = NanaBox::RuntimeStorage::RequireProtectedStorage(Root);
        Check(static_cast<bool>(Pin), "RuntimeStorage accepts explicit current-user FullControl ACE");
    }
    catch (winrt::hresult_error const&)
    {
        Check(false, "RuntimeStorage accepts explicit current-user FullControl ACE");
    }

    auto Parent = Root / L"inherited-parent";
    if (!::CreateDirectoryW(Parent.c_str(), nullptr)) throw std::runtime_error("CreateDirectoryW parent failed");
    SetUserAcl(Parent.wstring(), SidText, true);
    auto Child = Parent / L"inherited-child";
    if (!::CreateDirectoryW(Child.c_str(), nullptr)) throw std::runtime_error("CreateDirectoryW child failed");
    Check(HasUserAce(Child.wstring(), User.Value, true), "temporary child inherits a current-user ACE");
    try
    {
        auto Pin = NanaBox::RuntimeStorage::RequireProtectedStorage(Child);
        Check(static_cast<bool>(Pin), "RuntimeStorage accepts inherited current-user ACE");
    }
    catch (winrt::hresult_error const&)
    {
        Check(false, "RuntimeStorage accepts inherited current-user ACE");
    }
}
}

int main()
{
    try
    {
        LocalSid Users(L"S-1-5-32-545");
        LocalSid AuthenticatedUsers(L"S-1-5-11");
        LocalSid Administrators(L"S-1-5-32-544");
        LocalSid System(L"S-1-5-18");
        LocalSid Installer(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464");

        AclFixture AddFile;
        AddFile.Allow(Users.Value, FILE_ADD_FILE);
        Check(Accepts(AddFile.Value, true, true, Installer.Value), "valid ACL with Users FILE_ADD_FILE remains accepted");
        Check(Accepts(AddFile.Value, true, false, Installer.Value), "create-only rights remain allowed on higher ancestors");
        Check(Accepts(AddFile.Value, false, true, Installer.Value), "existing-entry pins retain prior create-only behavior");

        AclFixture AddDirectory;
        AddDirectory.Allow(Users.Value, FILE_ADD_SUBDIRECTORY);
        Check(Accepts(AddDirectory.Value, true, true, Installer.Value), "valid ACL with Users FILE_ADD_SUBDIRECTORY remains accepted");

        AclFixture AuthenticatedCreate;
        AuthenticatedCreate.Allow(AuthenticatedUsers.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY);
        Check(Accepts(AuthenticatedCreate.Value, true, true, Installer.Value), "valid ACL with Authenticated Users create-only ACE remains accepted");

        AclFixture AdministratorsCreate;
        AdministratorsCreate.Allow(Administrators.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY);
        Check(Accepts(AdministratorsCreate.Value, true, true, Installer.Value), "Administrators create rights remain trusted");

        AclFixture SystemCreate;
        SystemCreate.Allow(System.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY);
        Check(Accepts(SystemCreate.Value, true, true, Installer.Value), "SYSTEM create rights remain trusted");

        AclFixture InstallerCreate;
        InstallerCreate.Allow(Installer.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY);
        Check(Accepts(InstallerCreate.Value, true, true, Installer.Value), "TrustedInstaller create rights remain trusted");

        AclFixture InheritOnly;
        InheritOnly.Allow(Users.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY,
                          OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE);
        Check(Accepts(InheritOnly.Value, true, true, Installer.Value), "INHERIT_ONLY ACE does not grant access on the directory itself");

        AclFixture ReadOnly;
        ReadOnly.Allow(Users.Value, FILE_READ_DATA | FILE_READ_ATTRIBUTES);
        Check(Accepts(ReadOnly.Value, true, true, Installer.Value), "untrusted read-only ACE remains accepted");

        AclFixture Delete;
        Delete.Allow(Users.Value, DELETE);
        Check(Accepts(Delete.Value, true, false, Installer.Value), "valid ACL with DELETE ACE remains accepted");

        AclFixture WriteData;
        WriteData.Allow(Users.Value, FILE_WRITE_DATA);
        Check(Accepts(WriteData.Value, true, true, Installer.Value), "valid ACL with FILE_WRITE_DATA remains accepted");

        AclFixture AppendData;
        AppendData.Allow(Users.Value, FILE_APPEND_DATA);
        Check(Accepts(AppendData.Value, true, true, Installer.Value), "valid ACL with FILE_APPEND_DATA remains accepted");

        AclFixture Empty;
        Check(Accepts(Empty.Value, true, true, Installer.Value), "an empty valid ACL remains accepted");
        Check(!Accepts(nullptr, true, true, Installer.Value), "a null ACL is rejected");
        CheckRuntimeStorageLocalAcls();
    }
    catch (std::exception const& Error)
    {
        std::cerr << "fixture setup/runtime failure: " << Error.what() << '\n';
        return 2;
    }

    std::cout << "Checks=" << Checks << " Failures=" << Failures << '\n';
    return Failures ? 1 : 0;
}
