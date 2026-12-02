#include "CheckpointArtifactAncestorAcl.h"

#include <sddl.h>
#include <array>
#include <iostream>
#include <stdexcept>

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
        Check(!Accepts(AddFile.Value, true, true, Installer.Value), "Users FILE_ADD_FILE is denied at the leaf parent");
        Check(Accepts(AddFile.Value, true, false, Installer.Value), "create-only rights remain allowed on higher ancestors");
        Check(Accepts(AddFile.Value, false, true, Installer.Value), "existing-entry pins retain prior create-only behavior");

        AclFixture AddDirectory;
        AddDirectory.Allow(Users.Value, FILE_ADD_SUBDIRECTORY);
        Check(!Accepts(AddDirectory.Value, true, true, Installer.Value), "Users FILE_ADD_SUBDIRECTORY is denied at the leaf parent");

        AclFixture AuthenticatedCreate;
        AuthenticatedCreate.Allow(AuthenticatedUsers.Value, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY);
        Check(!Accepts(AuthenticatedCreate.Value, true, true, Installer.Value), "Authenticated Users create-only ACE is denied at the leaf parent");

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
        Check(!Accepts(Delete.Value, true, false, Installer.Value), "untrusted DELETE remains rejected on ancestors");

        AclFixture WriteData;
        WriteData.Allow(Users.Value, FILE_WRITE_DATA);
        Check(!Accepts(WriteData.Value, true, true, Installer.Value), "FILE_WRITE_DATA alias is denied at the leaf parent");

        AclFixture AppendData;
        AppendData.Allow(Users.Value, FILE_APPEND_DATA);
        Check(!Accepts(AppendData.Value, true, true, Installer.Value), "FILE_APPEND_DATA alias is denied at the leaf parent");

        AclFixture Empty;
        Check(Accepts(Empty.Value, true, true, Installer.Value), "an empty valid ACL remains accepted");
        Check(!Accepts(nullptr, true, true, Installer.Value), "a null ACL is rejected");
    }
    catch (std::exception const& Error)
    {
        std::cerr << "fixture setup/runtime failure: " << Error.what() << '\n';
        return 2;
    }

    std::cout << "Checks=" << Checks << " Failures=" << Failures << '\n';
    return Failures ? 1 : 0;
}
