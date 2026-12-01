#include "pch.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemNamespaceLock.h"
#include "../GuestTool/GuestFilesystemWinFspStartupAccess.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <ShlObj.h>
#include <npapi.h>
#include <winnetwk.h>
#include <ktmw32.h>
#include <bcrypt.h>
#include <set>
#pragma comment(lib,"ktmw32.lib")
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"mpr.lib")

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    // All discovery pointers and the installation record change in one registry
    // transaction. Failure (including process exit) retains the previous set.
    thread_local HANDLE RegistrationTransaction=nullptr;
    struct Transaction
    {
        winrt::handle Value;
        Transaction():Value(::CreateTransaction(nullptr,nullptr,0,0,0,0,nullptr))
        {if(Value.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();RegistrationTransaction=Value.get();}
        ~Transaction(){RegistrationTransaction=nullptr;}
        void Commit(){winrt::check_bool(::CommitTransaction(Value.get()));}
    };
    Session::Key Open(std::wstring const& path,bool optional=false,REGSAM rights=KEY_READ|READ_CONTROL)
    {
        Session::Key key;
        auto code=::RegOpenKeyTransactedW(HKEY_LOCAL_MACHINE,path.c_str(),REG_OPTION_OPEN_LINK,
            rights|KEY_WOW64_64KEY,&key.Value,RegistrationTransaction,nullptr);
        if(optional&&code==ERROR_FILE_NOT_FOUND)return key;
        winrt::check_win32(code);Session::TrustedRegistry(key.Value);return key;
    }
    struct Package
    {
        std::vector<winrt::handle> Guards;
        winrt::handle OpenFile(std::filesystem::path const& path)
        {
            winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};
            winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
            winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileStandardInfo,&standard,sizeof(standard)));
            if((attributes.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||standard.NumberOfLinks!=1)
                throw winrt::hresult_access_denied();
            Hosted::Local storage;PSID owner=nullptr;PACL acl=nullptr;
            winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                &owner,nullptr,&acl,nullptr,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&storage.Value)));
            if(!owner||!Session::TrustedSid(owner)||!acl)throw winrt::hresult_access_denied();
            GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceFlags&INHERIT_ONLY_ACE||header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
                auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=ace->Mask;::MapGenericMask(&mask,&mapping);
                if((mask&(FILE_WRITE_DATA|FILE_APPEND_DATA|FILE_WRITE_EA|FILE_WRITE_ATTRIBUTES|DELETE|WRITE_DAC|WRITE_OWNER))&&
                    !Session::TrustedSid(&ace->SidStart))throw winrt::hresult_access_denied();
            }
            return file;
        }
        std::string Digest(HANDLE file)
        {
            BCRYPT_HASH_HANDLE hash=nullptr;
            winrt::check_hresult(HRESULT_FROM_NT(::BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)));
            struct Cleanup{BCRYPT_HASH_HANDLE Value;~Cleanup(){::BCryptDestroyHash(Value);}} cleanup{hash};
            BYTE buffer[65536];DWORD count=0;
            do{winrt::check_bool(::ReadFile(file,buffer,sizeof(buffer),&count,nullptr));
                winrt::check_hresult(HRESULT_FROM_NT(::BCryptHashData(hash,buffer,count,0)));}while(count);
            BYTE bytes[32]{};winrt::check_hresult(HRESULT_FROM_NT(::BCryptFinishHash(hash,bytes,sizeof(bytes),0)));
            std::string result;for(auto value:bytes){result+="0123456789abcdef"[value>>4];result+="0123456789abcdef"[value&15];}return result;
        }
        explicit Package(std::filesystem::path const& directory)
        {
            auto manifest=OpenFile(directory/L"package.json");LARGE_INTEGER size{};winrt::check_bool(::GetFileSizeEx(manifest.get(),&size));
            if(size.QuadPart<=0||size.QuadPart>65536)throw winrt::hresult_invalid_argument();
            std::string text(static_cast<size_t>(size.QuadPart),'\0');DWORD read=0;
            winrt::check_bool(::ReadFile(manifest.get(),text.data(),static_cast<DWORD>(text.size()),&read,nullptr));
            if(read!=text.size())throw winrt::hresult_access_denied();
            auto record=nlohmann::json::parse(text);
#if defined(_M_ARM64)
            constexpr char architecture[]="arm64";
#else
            constexpr char architecture[]="x64";
#endif
            auto native=record.at("Architecture").get<std::string>();
            std::transform(native.begin(),native.end(),native.begin(),[](unsigned char ch){return static_cast<char>(::tolower(ch));});
            auto const& files=record.at("Files");
            if(record.at("Version")!=1||native!=architecture||!files.is_array()||files.empty()||files.size()>64)
                throw winrt::hresult_invalid_argument();
            std::set<std::wstring> names;
            for(auto const& entry:files)
            {
                auto name=winrt::to_hstring(entry.at("Name").get<std::string>());std::wstring leaf(name);
                if(leaf.empty()||leaf==L"."||leaf==L".."||leaf.find_first_of(L"\\/:\0")!=leaf.npos||leaf.find(L'\0')!=leaf.npos)
                    throw winrt::hresult_invalid_argument();
                std::wstring folded=leaf;std::transform(folded.begin(),folded.end(),folded.begin(),[](wchar_t ch){return static_cast<wchar_t>(::towlower(ch));});
                if(!names.emplace(folded).second)throw winrt::hresult_invalid_argument();
                auto file=OpenFile(directory/leaf);LARGE_INTEGER length{};winrt::check_bool(::GetFileSizeEx(file.get(),&length));
                auto expected=entry.at("SHA256").get<std::string>();
                std::transform(expected.begin(),expected.end(),expected.begin(),[](unsigned char ch){return static_cast<char>(::tolower(ch));});
                if(!entry.at("Size").is_number_unsigned()||entry.at("Size").get<uint64_t>()!=static_cast<uint64_t>(length.QuadPart)||
                    expected.size()!=64||Digest(file.get())!=expected)throw winrt::hresult_access_denied(L"Host package integrity verification failed.");
                Guards.push_back(std::move(file));
            }
            auto provider=directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll";
            if(::GetFileAttributesW(provider.c_str())!=INVALID_FILE_ATTRIBUTES&&!names.count(L"nanabox.guestfilesystem.networkprovider.dll"))
                throw winrt::hresult_access_denied(L"The namespace provider is absent from the host manifest.");
            for(auto required:{L"nanabox.exe",L"nanabox.desktophost.exe",L"nanabox.guestfilesystem.session.exe",L"nanabox-plan9-winfsp.exe",L"resources.pri",L"license.md"})
                if(!names.count(required))throw winrt::hresult_invalid_argument(L"A required host package component is missing.");
            Guards.push_back(std::move(manifest));
        }
    };
    void Write(Session::Key const& key,wchar_t const* name,std::wstring const& value)
    {auto code=::RegSetValueExW(key.Value,name,0,REG_SZ,reinterpret_cast<BYTE const*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
    Session::Key Create(std::wstring const& path,bool owned,wchar_t const* owner=Session::InstallationOwner)
    {
        auto existing=Open(path,true,KEY_READ|KEY_WRITE|READ_CONTROL);
        if(existing.Value){if(owned&&Session::Read(existing,L"NanaBoxOwner")!=owner)throw winrt::hresult_access_denied();return existing;}
        Hosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};Session::Key key;DWORD disposition=0;
        auto code=::RegCreateKeyTransactedW(HKEY_LOCAL_MACHINE,path.c_str(),0,nullptr,0,KEY_READ|KEY_WRITE|READ_CONTROL|KEY_WOW64_64KEY,&attributes,&key.Value,&disposition,RegistrationTransaction,nullptr);
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));Session::TrustedRegistry(key.Value);
        if(disposition!=REG_CREATED_NEW_KEY)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        if(owned)Write(key,L"NanaBoxOwner",owner);return key;
    }
    void Permission(Session::Key const& key,wchar_t const* name)
    {
        Hosted::Local security;
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:P(A;;0xb;;;SY)(A;;0xb;;;IU)",SDDL_REVISION_1,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&security.Value),nullptr));
        auto length=::GetSecurityDescriptorLength(security.Value);
        auto code=::RegSetValueExW(key.Value,name,0,REG_BINARY,static_cast<BYTE const*>(security.Value),length);
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
    }
    void Verify(Session::Key const& configuration,bool images=true)
    {
        if(Session::Read(configuration,L"NanaBoxOwner")!=Session::InstallationOwner||Session::Read(configuration,L"RuntimeService")!=L"NanaBox.Runtime")
            throw winrt::hresult_access_denied();
        if(!images)return;
        for(auto field:{L"Frontend",L"Host",L"SessionAgent"})
        {auto path=Session::Read(configuration,field);auto pin=WinFsp::GuestProfiles(nullptr,path).PinExecutable();}
    }
    DWORD ProviderNumber(Session::Key const& key,wchar_t const* name)
    {
        DWORD value=0,bytes=sizeof(value);
        winrt::check_win32(::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_DWORD,nullptr,&value,&bytes));
        if(bytes!=sizeof(value))throw winrt::hresult_access_denied();return value;
    }
    std::wstring ProviderImage(Session::Key const& key)
    {
        std::vector<wchar_t> value(32768);DWORD bytes=static_cast<DWORD>(value.size()*sizeof(wchar_t));
        winrt::check_win32(::RegGetValueW(key.Value,nullptr,L"ProviderPath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,
            nullptr,value.data(),&bytes));
        if(bytes<sizeof(wchar_t)||bytes>value.size()*sizeof(wchar_t)||bytes%sizeof(wchar_t)||
            value[bytes/sizeof(wchar_t)-1]||wcsnlen_s(value.data(),value.size())!=bytes/sizeof(wchar_t)-1)
            throw winrt::hresult_access_denied();
        return {value.data(),bytes/sizeof(wchar_t)-1};
    }
    bool NamespaceProvider(std::filesystem::path const& directory)
    {
        constexpr wchar_t servicePath[]=L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace";
        auto childPath=std::wstring(servicePath)+L"\\NetworkProvider";
        auto service=Open(servicePath,true);auto existing=Open(childPath,true);
        if(service.Value&&Session::Read(service,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
        if(existing.Value&&(!service.Value||Session::Read(existing,L"NanaBoxOwner")!=Session::MappingOwner))
            throw winrt::hresult_access_denied(L"A foreign namespace provider registration was retained.");
        auto dll=(directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll").wstring();
        auto attributes=::GetFileAttributesW(dll.c_str());bool packaged=attributes!=INVALID_FILE_ATTRIBUTES;
        // An existing provider can be loaded by Explorer or live in its own
        // immutable package. Host upgrades never replace that identity.
        if(existing.Value){dll=ProviderImage(existing);packaged=false;}
        if(!packaged)
        {
            if(!existing.Value)
            {auto code=::GetLastError();if(code!=ERROR_FILE_NOT_FOUND&&code!=ERROR_PATH_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
            // A separately installed, owned content-addressed package is valid
            // host support too. Verify it instead of reporting it absent.
            if(!existing.Value)return false;
            dll=ProviderImage(existing);
        }
        auto pin=WinFsp::GuestProfiles(nullptr,dll).PinLibrary();
        HMODULE module=::LoadLibraryExW(pin.Path().c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(module);
        struct Library{HMODULE Value;~Library(){::FreeLibrary(Value);}} library{module};
        using Caps=DWORD(WINAPI*)(DWORD);auto caps=reinterpret_cast<Caps>(::GetProcAddress(module,"NPGetCaps"));
        if(!caps)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        auto type=caps(WNNC_NET_TYPE);
        if(!(type&0xffff0000u)||(type&0xffffu))throw winrt::hresult_invalid_argument(L"The namespace provider requires an explicit provider-specific network type.");
        if(existing.Value)
        {
            if(!Session::Equal(ProviderImage(existing),pin.Path())||ProviderNumber(existing,L"NanaBoxNetworkType")!=type||
                ProviderNumber(existing,L"Class")!=1||Session::Read(existing,L"Name")!=L"NanaBox Guest Files")
                throw winrt::hresult_illegal_method_call(L"Unregister the existing owned namespace provider before replacing its identity.");
        }
        wchar_t providerName[32768]{};DWORD characters=ARRAYSIZE(providerName);
        auto collision=::WNetGetProviderNameW(type,providerName,&characters);
        if(collision==ERROR_SUCCESS)
        {
            if(!existing.Value||std::wstring_view(providerName)!=L"NanaBox Guest Files")
                throw winrt::hresult_access_denied(L"Another network provider claims this type.");
        }
        else if(collision!=ERROR_NO_NETWORK)winrt::throw_hresult(HRESULT_FROM_WIN32(collision));
        if(!packaged)return true;
        // Both keys carry the same markers used by the script installer and
        // native maintenance. No trusted-but-foreign child is adopted.
        auto parent=Create(servicePath,true,Session::MappingOwner);
        auto key=Create(childPath,true,Session::MappingOwner);
        Write(key,L"Name",L"NanaBox Guest Files");
        auto code=::RegSetValueExW(key.Value,L"ProviderPath",0,REG_EXPAND_SZ,reinterpret_cast<BYTE const*>(pin.Path().c_str()),static_cast<DWORD>((pin.Path().size()+1)*sizeof(wchar_t)));
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));DWORD providerClass=1;
        code=::RegSetValueExW(key.Value,L"Class",0,REG_DWORD,reinterpret_cast<BYTE const*>(&providerClass),sizeof(providerClass));
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
        code=::RegSetValueExW(key.Value,L"NanaBoxNetworkType",0,REG_DWORD,reinterpret_cast<BYTE const*>(&type),sizeof(type));
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
        auto order=Open(L"SYSTEM\\CurrentControlSet\\Control\\NetworkProvider\\Order",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
        auto previous=Session::Read(order,L"ProviderOrder");std::wstring updated=L"NanaBox.GuestFilesystem.Namespace";
        size_t offset=0;
        while(offset<=previous.size())
        {
            auto next=previous.find(L',',offset);auto entry=previous.substr(offset,next==previous.npos?previous.size()-offset:next-offset);
            if(!entry.empty()&&!Session::Equal(entry,L"NanaBox.GuestFilesystem.Namespace"))updated+=L","+entry;
            if(next==previous.npos)break;offset=next+1;
        }
        Write(order,L"ProviderOrder",updated);return true;
    }
}

void NanaBox::EnsureGuestFilesystemHostRegistration(bool repair)
{
    if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
    GuestFilesystemNamespaceLock lock;
    // The candidate is always the protected image executing this operation.
    // Existing hosted profiles continue to refer to their immutable old package.
    auto image=Hosted::Image(::GetCurrentProcess());
    Transaction transaction;
    std::wstring previousAgent;
    if(auto existing=Open(Session::InstallationRoot,true);existing.Value)
    {
        Verify(existing,false);previousAgent=Session::Read(existing,L"SessionAgent");
        if(auto pending=Open(std::wstring(Session::InstallationRoot)+L"\\Maintenance",true);pending.Value)
            throw winrt::hresult_illegal_method_call(L"Finish the pending uninstall before upgrading host support.");
    }
    else if(repair)throw winrt::hresult_illegal_method_call(L"Install protected host support before requesting repair.");
    if(!Session::Equal(std::filesystem::path(image).filename().wstring(),L"NanaBox.exe"))throw winrt::hresult_access_denied();
    auto sourcePin=WinFsp::GuestProfiles(nullptr,image).PinExecutable();
    auto directory=std::filesystem::path(image).parent_path();auto frontend=(directory/L"nanabox-plan9-winfsp.exe").wstring();
    auto agent=(directory/L"NanaBox.GuestFilesystem.Session.exe").wstring();auto desktop=(directory/L"NanaBox.DesktopHost.exe").wstring();
    auto frontendPin=WinFsp::GuestProfiles(nullptr,frontend).PinExecutable();auto agentPin=WinFsp::GuestProfiles(nullptr,agent).PinExecutable();
    auto desktopPin=WinFsp::GuestProfiles(nullptr,desktop).PinExecutable();
    Package package(directory);
    // Verify the real installed WinFsp before publishing automatic startup.
    (void)Session::WinFspModule();
    if(repair)GuestFilesystemRpc::EnsureWinFspStartupAccess(Session::WinFspModule());
    wchar_t classText[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,classText,ARRAYSIZE(classText))!=0);
    auto classPath=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+classText;
    auto applicationPath=std::wstring(L"SOFTWARE\\Classes\\AppID\\")+classText;
    auto type=Create(classPath,true);auto server=Create(classPath+L"\\LocalServer32",true);auto application=Create(applicationPath,true);
    auto command=L"\""+agent+L"\" --serve";
    Write(server,nullptr,command);Write(type,L"AppID",classText);
    Write(application,L"RunAs",L"Interactive User");Permission(application,L"AccessPermission");Permission(application,L"LaunchPermission");
    auto startup=Open(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
    DWORD existingType=0,existingSize=0;auto status=::RegQueryValueExW(startup.Value,L"NanaBoxGuestFilesystemSession",nullptr,&existingType,nullptr,&existingSize);
    if(status==ERROR_SUCCESS&&(Session::Read(startup,L"NanaBoxGuestFilesystemSession")!=command&&
        (previousAgent.empty()||Session::Read(startup,L"NanaBoxGuestFilesystemSession")!=L"\""+previousAgent+L"\" --serve")))
        throw winrt::hresult_access_denied(L"Another installation owns the guest filesystem sign-in entry.");
    if(status!=ERROR_SUCCESS&&status!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(status));
    Write(startup,L"NanaBoxGuestFilesystemSession",command);
    PWSTR common=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData,KF_FLAG_DEFAULT,nullptr,&common));
    std::wstring runtime=(std::filesystem::path(common)/L"NanaBox"/L"Runtime").wstring();::CoTaskMemFree(common);
    auto namespaceInstalled=NamespaceProvider(directory);
    auto parent=Create(L"SOFTWARE\\NanaBox",false);auto configuration=Create(Session::InstallationRoot,true);
    Write(configuration,L"Frontend",frontend);Write(configuration,L"Host",image);Write(configuration,L"SessionAgent",agent);
    Write(configuration,L"RuntimeRoot",runtime);Write(configuration,L"RuntimeService",L"NanaBox.Runtime");
    DWORD discovery=namespaceInstalled?1:0;auto code=::RegSetValueExW(configuration.Value,L"NamespaceProviderInstalled",0,REG_DWORD,
        reinterpret_cast<BYTE const*>(&discovery),sizeof(discovery));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));Verify(configuration);
    transaction.Commit();
}
