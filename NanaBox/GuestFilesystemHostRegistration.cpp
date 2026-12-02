#include "pch.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemNamespaceLock.h"
#include "GuestFilesystemInstallRecovery.h"
#include "../GuestTool/GuestFilesystemWinFspStartupAccess.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <ShlObj.h>
#include <npapi.h>
#include <winnetwk.h>
#include <bcrypt.h>
#include <set>
#include <cstdio>
#include <Mile.Helpers.CppBase.h>
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"mpr.lib")

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    // Fixed operation labels only: registry paths and account data never enter
    // diagnostics. Capture the original result before logging can change it.
    [[noreturn]] void RegistrationFailure(char const* operation,DWORD code,char const* target="none")
    {
        auto result=HRESULT_FROM_WIN32(code);
        auto source=::RegisterEventSourceW(nullptr,L"NanaBox");
        if(source)
        {
            char message[256]{};
            std::snprintf(message,sizeof(message),
                "Guest filesystem support failed at %s (%s): Win32 %lu, HRESULT 0x%08lX (process %lu)",
                operation,target,code,static_cast<unsigned long>(result),::GetCurrentProcessId());
            char const* strings[]{message};
            (void)::ReportEventA(source,EVENTLOG_ERROR_TYPE,0,1001,nullptr,1,0,strings,nullptr);
            (void)::DeregisterEventSource(source);
        }
        winrt::throw_hresult(result);
    }
    char const* RegistrationTarget(std::wstring const& path)noexcept
    {
        if(path.empty())return "HKLM aggregate root";
        if(path==L"SOFTWARE"||path.rfind(L"SOFTWARE\\",0)==0)return "HKLM SOFTWARE hive";
        if(path==L"SYSTEM"||path.rfind(L"SYSTEM\\",0)==0)return "HKLM SYSTEM hive";
        return "unexpected registry target";
    }
    // All installer writers share the namespace mutex. A durable intent is
    // retained until the complete installation record has been committed.
    thread_local std::vector<std::wstring> RecoverableKeys;
    Session::Key Open(std::wstring const& path,bool optional=false,REGSAM rights=KEY_READ|READ_CONTROL)
    {
        try{return Session::Open(path,optional,rights);}
        catch(Hosted::Failure const& error){RegistrationFailure("RegOpenKeyExW exact protected chain",error.Code,RegistrationTarget(path));}
    }
    void Write(Session::Key const& key,wchar_t const* name,std::wstring const& value)
    {if(value.size()>32766)throw winrt::hresult_invalid_argument(L"Installation metadata exceeds its bound.");auto code=::RegSetValueExW(key.Value,name,0,REG_SZ,reinterpret_cast<BYTE const*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
    Session::Key Create(std::wstring const& path,bool owned,wchar_t const* owner=Session::InstallationOwner)
    {
        auto existing=Open(path,true,KEY_READ|KEY_WRITE|READ_CONTROL);
        if(existing.Value)
        {
            if(owned)
            {
                auto marker=Session::OptionalRead(existing,L"NanaBoxOwner");
                if(!marker&&std::any_of(RecoverableKeys.begin(),RecoverableKeys.end(),[&](auto const& expected){return Session::Equal(path,expected);}))
                {
                    DWORD children=0,values=0;
                    winrt::check_win32(::RegQueryInfoKeyW(existing.Value,nullptr,nullptr,nullptr,&children,nullptr,nullptr,&values,nullptr,nullptr,nullptr,nullptr));
                    if(children||values)throw winrt::hresult_access_denied(L"An unmarked nonempty installation key was retained.");
                    Write(existing,L"NanaBoxOwner",owner);marker=std::wstring(owner);
                }
                if(!marker||*marker!=owner)throw winrt::hresult_access_denied();
            }
            return existing;
        }
        Hosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};Session::Key key;DWORD disposition=0;
        auto split=path.find_last_of(L'\\');if(split==path.npos)throw winrt::hresult_invalid_argument();
        auto parent=Open(path.substr(0,split),false,KEY_READ|KEY_CREATE_SUB_KEY|READ_CONTROL);
        auto leaf=path.substr(split+1);
        auto code=::RegCreateKeyExW(parent.Value,leaf.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,
            KEY_READ|KEY_WRITE|READ_CONTROL|KEY_WOW64_64KEY,&attributes,&key.Value,&disposition);
        if(code)RegistrationFailure("RegCreateKeyExW protected parent",code,RegistrationTarget(path));Session::TrustedRegistry(key.Value);
        key.Ancestors.push_back(std::move(parent));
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
        if(Session::Read(configuration,L"NanaBoxOwner")!=Session::InstallationOwner)throw winrt::hresult_access_denied();
        auto installation=Session::Installed();
        for(auto const& path:{installation.Frontend,installation.Host,installation.Agent})
        {auto pin=WinFsp::GuestProfiles(nullptr,path).PinExecutable();}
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
    void VerifyStartup(Session::Key const& startup,std::wstring const& command,std::wstring const& previousAgent)
    {
        DWORD existingType=0,existingSize=0;
        auto status=::RegQueryValueExW(startup.Value,L"NanaBoxGuestFilesystemSession",nullptr,&existingType,nullptr,&existingSize);
        if(status==ERROR_SUCCESS)
        {
            auto existing=Session::Read(startup,L"NanaBoxGuestFilesystemSession");
            if(existing!=command&&(previousAgent.empty()||existing!=L"\""+previousAgent+L"\" --serve"))
                throw winrt::hresult_access_denied(L"Another installation owns the guest filesystem sign-in entry.");
        }
        else if(status!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(status));
    }
    void VerifyProviderChildren(Session::Key const& key,bool service)
    {
        if(!key.Value)return;
        for(DWORD index=0;;++index)
        {
            wchar_t name[256]{};DWORD count=ARRAYSIZE(name);
            auto code=::RegEnumKeyExW(key.Value,index,name,&count,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)return;
            if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
            // Match maintenance's removable branch: only NetworkProvider is a
            // service child, and the provider itself must remain a leaf.
            if(!service||!Session::Equal(std::wstring(name,count),L"NetworkProvider"))
                throw winrt::hresult_access_denied(L"An unexpected provider child was retained.");
        }
    }
    bool NamespaceProvider(std::filesystem::path const& directory,bool resumeNewProvider,bool preflight=false)
    {
        constexpr wchar_t servicePath[]=L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace";
        auto childPath=std::wstring(servicePath)+L"\\NetworkProvider";
        if(resumeNewProvider&&::GetFileAttributesW((directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll").c_str())==INVALID_FILE_ATTRIBUTES)
            throw winrt::hresult_access_denied(L"The pending provider package is unavailable.");
        if(resumeNewProvider)
        {
            // This exact journal predates creation of either owned provider key.
            // Complete empty/marked crash remnants through the normal creator.
            auto parent=Create(servicePath,true,Session::MappingOwner);
            auto child=Create(childPath,true,Session::MappingOwner);
        }
        auto service=Open(servicePath,true);auto existing=Open(childPath,true);
        if(service.Value&&Session::Read(service,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
        if(existing.Value&&(!service.Value||Session::Read(existing,L"NanaBoxOwner")!=Session::MappingOwner))
            throw winrt::hresult_access_denied(L"A foreign namespace provider registration was retained.");
        VerifyProviderChildren(service,true);
        VerifyProviderChildren(existing,false);
        auto dll=(directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll").wstring();
        auto attributes=::GetFileAttributesW(dll.c_str());bool packaged=attributes!=INVALID_FILE_ATTRIBUTES;
        // An existing provider can be loaded by Explorer or live in its own
        // immutable package. Host upgrades never replace that identity.
        if(existing.Value&&!resumeNewProvider){dll=ProviderImage(existing);packaged=false;}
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
        if(existing.Value&&!resumeNewProvider)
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
        // Validate shared discovery metadata before creating provider keys.
        auto order=Open(L"SYSTEM\\CurrentControlSet\\Control\\NetworkProvider\\Order",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
        auto previous=Session::Read(order,L"ProviderOrder");std::wstring updated=L"NanaBox.GuestFilesystem.Namespace";
        size_t offset=0;
        while(offset<=previous.size())
        {
            auto next=previous.find(L',',offset);auto entry=previous.substr(offset,next==previous.npos?previous.size()-offset:next-offset);
            if(!entry.empty()&&!Session::Equal(entry,L"NanaBox.GuestFilesystem.Namespace"))updated+=L","+entry;
            if(next==previous.npos)break;offset=next+1;
        }
        if(updated.size()>32766)throw winrt::hresult_invalid_argument(L"Installation metadata exceeds its bound.");
        if(preflight)return true;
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
        if(Session::Read(order,L"ProviderOrder")!=previous)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        Write(order,L"ProviderOrder",updated);winrt::check_win32(::RegFlushKey(order.Value));return true;
    }
}

void NanaBox::EnsureGuestFilesystemHostRegistration(bool repair)
{
    if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
    auto image=Hosted::Image(::GetCurrentProcess());
    if(repair)
    {
        // The service's own executable need not be a GuestFS package. Repair
        // runs the validated installed candidate through its normal entry.
        auto selected=Session::Installed(true);
        if(!Session::Equal(image,selected.Host))
        {
            auto pin=WinFsp::GuestProfiles(nullptr,selected.Host).PinExecutable();
            std::optional<Session::Package> package;
            if(!selected.Manifest.empty())
            {
                package.emplace(std::filesystem::path(pin.Path()).parent_path());
                if(package->ManifestDigest!=winrt::to_string(selected.Manifest))throw winrt::hresult_access_denied();
            }
            auto command=L"\""+pin.Path()+L"\" --guest-files-install-support";
            STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
            winrt::check_bool(::CreateProcessW(pin.Path().c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                std::filesystem::path(pin.Path()).parent_path().c_str(),&startup,&child));
            winrt::handle process(child.hProcess),thread(child.hThread);
            auto wait=::WaitForSingleObject(process.get(),90000);
            if(wait!=WAIT_OBJECT_0)winrt::throw_hresult(HRESULT_FROM_WIN32(wait==WAIT_TIMEOUT?ERROR_TIMEOUT: ::GetLastError()));
            DWORD code=0;winrt::check_bool(::GetExitCodeProcess(process.get(),&code));
            if(code)winrt::throw_hresult(code<65536?HRESULT_FROM_WIN32(code):static_cast<HRESULT>(code));
            return;
        }
    }
    GuestFilesystemNamespaceLock lock;
    if(!Session::Equal(std::filesystem::path(image).filename().wstring(),L"NanaBox.exe"))throw winrt::hresult_access_denied();
    auto sourcePin=WinFsp::GuestProfiles(nullptr,image).PinExecutable();
    auto directory=std::filesystem::path(image).parent_path();auto frontend=(directory/L"nanabox-plan9-winfsp.exe").wstring();
    auto agent=(directory/L"NanaBox.GuestFilesystem.Session.exe").wstring();auto desktop=(directory/L"NanaBox.DesktopHost.exe").wstring();
    auto frontendPin=WinFsp::GuestProfiles(nullptr,frontend).PinExecutable();auto agentPin=WinFsp::GuestProfiles(nullptr,agent).PinExecutable();
    auto desktopPin=WinFsp::GuestProfiles(nullptr,desktop).PinExecutable();
    Session::Package package(directory);
    (void)Session::WinFspModule();
    PWSTR common=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData,KF_FLAG_DEFAULT,nullptr,&common));
    std::wstring runtime=(std::filesystem::path(common)/L"NanaBox"/L"Runtime").wstring();::CoTaskMemFree(common);
    nlohmann::json candidate{{"Version",2},{"Host",winrt::to_string(image)},{"Frontend",winrt::to_string(frontend)},
        {"SessionAgent",winrt::to_string(agent)},{"RuntimeRoot",winrt::to_string(runtime)},
        {"RuntimeService","NanaBox.Runtime"},{"ManifestSHA256",package.ManifestDigest}};
    (void)Session::ParseInstallation(candidate);
    wchar_t classText[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,classText,ARRAYSIZE(classText))!=0);
    auto classPath=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+classText;
    auto applicationPath=std::wstring(L"SOFTWARE\\Classes\\AppID\\")+classText;
    auto parent=Create(Session::InstallationParent,false);
    auto pending=Session::PendingInstallation();std::wstring previousAgent;
    constexpr wchar_t providerKey[]=L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace\\NetworkProvider";
    auto oldProvider=Open(providerKey,true);bool providerPreviouslyPresent=static_cast<bool>(oldProvider.Value);
    bool packagedProvider=::GetFileAttributesW((directory/L"NanaBox.GuestFilesystem.NetworkProvider.dll").c_str())!=INVALID_FILE_ATTRIBUTES;
    if(pending)
    {
        if(pending->at("Candidate")!=candidate)throw winrt::hresult_illegal_method_call(L"Resume the pending protected package before installing another generation.");
        previousAgent=std::wstring(winrt::to_hstring(pending->at("PreviousAgent").get<std::string>()));
        providerPreviouslyPresent=pending->at("ProviderPreviouslyPresent").get<bool>();
    }
    else if(auto existing=Open(Session::InstallationRoot,true);existing.Value)
    {Verify(existing);previousAgent=Session::Installed().Agent;}
    if(auto uninstall=Open(std::wstring(Session::InstallationRoot)+L"\\Maintenance",true);uninstall.Value)
        throw winrt::hresult_illegal_method_call(L"Finish the pending uninstall before upgrading host support.");
    if(!previousAgent.empty()){auto pin=WinFsp::GuestProfiles(nullptr,previousAgent).PinExecutable();}
    nlohmann::json recoverable=nlohmann::json::array();
    if(pending)recoverable=pending->at("RecoverableKeys");
    else
    {
        std::vector<std::pair<std::wstring,std::wstring>> owned{{Session::InstallationRoot,Session::InstallationOwner},
            {classPath,Session::InstallationOwner},{classPath+L"\\LocalServer32",Session::InstallationOwner},{applicationPath,Session::InstallationOwner}};
        if(packagedProvider&&!providerPreviouslyPresent)
        {
            owned.emplace_back(L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace",Session::MappingOwner);
            owned.emplace_back(providerKey,Session::MappingOwner);
        }
        for(auto const& [path,owner]:owned)
        {
            auto key=Open(path,true);
            if(!key.Value)recoverable.push_back(winrt::to_string(path));
            else if(Session::Read(key,L"NanaBoxOwner")!=owner)throw winrt::hresult_access_denied(L"A foreign installation key was retained.");
        }
    }
    auto command=L"\""+agent+L"\" --serve";
    auto startup=Open(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
    VerifyStartup(startup,command,previousAgent);
    // Refuse known discovery conflicts before recording a fresh durable intent.
    // Existing pending operations retain their journal and crash-recovery path.
    if(!pending)(void)NamespaceProvider(directory,false,true);
    nlohmann::json journal{{"Version",1},{"Candidate",candidate},{"PreviousAgent",winrt::to_string(previousAgent)},{"ProviderPreviouslyPresent",providerPreviouslyPresent},{"RecoverableKeys",recoverable}};
    if(pending)journal=*pending;
    else {journal["Version"]=2;journal["Recovery"]=GuestFilesystemInstallRecovery::Baseline(previousAgent);}
    // One bounded intent is durable before any externally visible root changes.
    // A crash retains it. Readers reject pending state; normal repair replays
    // only this fully manifest-verified candidate, with the same ownership checks.
    if(!pending)
    {
        Write(parent,Session::PendingInstallationValue,std::wstring(winrt::to_hstring(journal.dump())));
        winrt::check_win32(::RegFlushKey(parent.Value));
    }
    for(auto const& key:recoverable)RecoverableKeys.emplace_back(winrt::to_hstring(key.get<std::string>()));
    auto reset=Mile::ScopeExitTaskHandler([](){RecoverableKeys.clear();});
    auto configuration=Create(Session::InstallationRoot,true);
    if(repair)GuestFilesystemRpc::EnsureWinFspStartupAccess(Session::WinFspModule());
    auto type=Create(classPath,true);auto server=Create(classPath+L"\\LocalServer32",true);auto application=Create(applicationPath,true);
    Write(server,nullptr,command);Write(type,L"AppID",classText);
    Write(application,L"RunAs",L"Interactive User");Permission(application,L"AccessPermission");Permission(application,L"LaunchPermission");
    GuestFilesystemInstallRecovery::Checkpoint(parent,journal,"COMWritten");
    VerifyStartup(startup,command,previousAgent);
    Write(startup,L"NanaBoxGuestFilesystemSession",command);
    GuestFilesystemInstallRecovery::Checkpoint(parent,journal,"DiscoveryWritten");
    auto namespaceInstalled=NamespaceProvider(directory,packagedProvider&&!providerPreviouslyPresent);
    GuestFilesystemInstallRecovery::Checkpoint(parent,journal,"ProviderWritten");
    if(Session::Read(server,nullptr)!=command||Session::Read(type,L"AppID")!=classText||
        Session::Read(application,L"RunAs")!=L"Interactive User"||Session::Read(startup,L"NanaBoxGuestFilesystemSession")!=command)
        throw winrt::hresult_access_denied(L"The prepared discovery roots changed before commit.");
    // Flushing a key flushes its hive. SOFTWARE discovery roots are durable
    // before the single complete-record commit; SYSTEM was flushed above.
    winrt::check_win32(::RegFlushKey(configuration.Value));
    DWORD discovery=namespaceInstalled?1:0;winrt::check_win32(::RegSetValueExW(configuration.Value,L"NamespaceProviderInstalled",0,
        REG_DWORD,reinterpret_cast<BYTE const*>(&discovery),sizeof(discovery)));
    Write(configuration,L"ActiveInstallation",std::wstring(winrt::to_hstring(candidate.dump())));
    winrt::check_win32(::RegFlushKey(configuration.Value));
    GuestFilesystemInstallRecovery::Checkpoint(parent,journal,"Committed");
    winrt::check_win32(::RegDeleteValueW(parent.Value,Session::PendingInstallationValue));
    winrt::check_win32(::RegFlushKey(parent.Value));
    Verify(configuration);
}
