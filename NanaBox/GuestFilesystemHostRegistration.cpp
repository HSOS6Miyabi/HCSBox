#include "pch.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemNamespaceLock.h"
#include "../GuestTool/GuestFilesystemWinFspStartupAccess.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <ShlObj.h>
#include <npapi.h>
#include <winnetwk.h>
#pragma comment(lib,"mpr.lib")

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    void Write(Session::Key const& key,wchar_t const* name,std::wstring const& value)
    {auto code=::RegSetValueExW(key.Value,name,0,REG_SZ,reinterpret_cast<BYTE const*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
    Session::Key Create(std::wstring const& path,bool owned,wchar_t const* owner=Session::InstallationOwner)
    {
        auto existing=Session::Open(path,true,KEY_READ|KEY_WRITE|READ_CONTROL);
        if(existing.Value){if(owned&&Session::Read(existing,L"NanaBoxOwner")!=owner)throw winrt::hresult_access_denied();return existing;}
        Hosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};Session::Key key;DWORD disposition=0;
        auto code=::RegCreateKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,nullptr,0,KEY_READ|KEY_WRITE|READ_CONTROL|KEY_WOW64_64KEY,&attributes,&key.Value,&disposition);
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
    void Verify(Session::Key const& configuration)
    {
        if(Session::Read(configuration,L"NanaBoxOwner")!=Session::InstallationOwner||Session::Read(configuration,L"RuntimeService")!=L"NanaBox.Runtime")
            throw winrt::hresult_access_denied();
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
        auto service=Session::Open(servicePath,true);auto existing=Session::Open(childPath,true);
        if(service.Value&&Session::Read(service,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
        if(existing.Value&&(!service.Value||Session::Read(existing,L"NanaBoxOwner")!=Session::MappingOwner))
            throw winrt::hresult_access_denied(L"A foreign namespace provider registration was retained.");
        auto dll=(directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll").wstring();
        auto attributes=::GetFileAttributesW(dll.c_str());bool packaged=attributes!=INVALID_FILE_ATTRIBUTES;
        if(!packaged)
        {
            auto code=::GetLastError();if(code!=ERROR_FILE_NOT_FOUND&&code!=ERROR_PATH_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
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
        auto order=Session::Open(L"SYSTEM\\CurrentControlSet\\Control\\NetworkProvider\\Order",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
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
    std::wstring image;
    if(auto existing=Session::Open(Session::InstallationRoot,true);existing.Value)
    {Verify(existing);if(!repair)return;image=Session::Read(existing,L"Host");}
    else
    {if(repair)throw winrt::hresult_illegal_method_call(L"Install protected host support before requesting repair.");image=Hosted::Image(::GetCurrentProcess());}
    auto sourcePin=WinFsp::GuestProfiles(nullptr,image).PinExecutable();
    auto directory=std::filesystem::path(image).parent_path();auto frontend=(directory/L"nanabox-plan9-winfsp.exe").wstring();
    auto agent=(directory/L"NanaBox.GuestFilesystem.Session.exe").wstring();auto desktop=(directory/L"NanaBox.DesktopHost.exe").wstring();
    auto frontendPin=WinFsp::GuestProfiles(nullptr,frontend).PinExecutable();auto agentPin=WinFsp::GuestProfiles(nullptr,agent).PinExecutable();
    auto desktopPin=WinFsp::GuestProfiles(nullptr,desktop).PinExecutable();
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
    auto startup=Session::Open(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
    DWORD existingType=0,existingSize=0;auto status=::RegQueryValueExW(startup.Value,L"NanaBoxGuestFilesystemSession",nullptr,&existingType,nullptr,&existingSize);
    if(status==ERROR_SUCCESS&&Session::Read(startup,L"NanaBoxGuestFilesystemSession")!=command)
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
}
