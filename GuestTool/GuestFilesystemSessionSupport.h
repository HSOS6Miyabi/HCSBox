// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemBootstrap.h"
#include <Mile.Json.h>
#include <winrt/base.h>
#include <optional>
#include <mutex>
#include <iterator>
#include <utility>
#include <set>
#include <bcrypt.h>
#include <objbase.h>
#include <cwchar>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::GuestFilesystemSession
{
    namespace Hosted=GuestFilesystemHosted;
    inline constexpr GUID ClassId{0xaf7d10ea,0x3b64,0x48a5,{0xb6,0x0e,0xcb,0x0d,0x93,0xf6,0xb5,0x12}};
    inline constexpr wchar_t MappingRoot[]=L"SOFTWARE\\NanaBox\\GuestFilesystemNamespace";
    inline constexpr wchar_t InstallationRoot[]=L"SOFTWARE\\NanaBox\\GuestFilesystemHost";
    inline constexpr wchar_t MappingOwner[]=L"NanaBox.GuestFilesystem.Namespace.v1";
    inline constexpr wchar_t InstallationOwner[]=L"NanaBox.GuestFilesystem.Host.v1";
    struct Key
    {
        HKEY Value=nullptr;std::vector<Key> Ancestors;Key()=default;Key(Key const&)=delete;Key& operator=(Key const&)=delete;
        Key(Key&& other)noexcept:Value(std::exchange(other.Value,nullptr)),Ancestors(std::move(other.Ancestors)){}
        Key& operator=(Key&& other)noexcept
        {
            if(this!=&other)
            {
                if(Value)::RegCloseKey(Value);
                Value=std::exchange(other.Value,nullptr);Ancestors=std::move(other.Ancestors);
            }
            return *this;
        }
        ~Key(){if(Value)::RegCloseKey(Value);}
    };
    inline bool Equal(std::wstring_view a,std::wstring_view b)
    {return a.size()==b.size()&&::CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;}
    inline bool TrustedSid(PSID sid)
    {
        if(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid))return true;
        Hosted::Local installer;
        return ::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer.Value)&&::EqualSid(sid,installer.Value);
    }
    inline bool TrustedRegistryWriteAce(PSID owner,PSID principal,BYTE flags)
    {
        if(!owner||!TrustedSid(owner)||!principal)return false;
        if(TrustedSid(principal))return true;
        // CREATOR_OWNER is an inheritance placeholder, not a generally trusted
        // writer. A registry container template is valid only after the current
        // object's owner passed the same trust check. Every opened child still
        // has its actual owner and effective write ACEs checked independently.
        return (flags&CONTAINER_INHERIT_ACE)&&::IsWellKnownSid(principal,WinCreatorOwnerSid);
    }
    inline void TrustedRegistry(HKEY key)
    {
        Hosted::Local storage;PSID owner=nullptr;PACL acl=nullptr;
        auto code=::GetSecurityInfo(key,SE_REGISTRY_KEY,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&storage.Value));
        if(code||!owner||!TrustedSid(owner)||!acl)throw Hosted::Failure("Untrusted filesystem installation registry");
        GENERIC_MAPPING mapping{KEY_READ,KEY_WRITE,KEY_EXECUTE,KEY_ALL_ACCESS};
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* raw=nullptr;if(!::GetAce(acl,i,&raw))throw Hosted::Failure("Invalid filesystem installation ACL");
            auto header=static_cast<ACE_HEADER*>(raw);if(header->AceFlags&INHERIT_ONLY_ACE)continue;
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw Hosted::Failure("Unsupported filesystem installation ACL");
            auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=ace->Mask;::MapGenericMask(&mask,&mapping);
            if((mask&(KEY_SET_VALUE|KEY_CREATE_SUB_KEY|KEY_CREATE_LINK|DELETE|WRITE_DAC|WRITE_OWNER))&&!TrustedRegistryWriteAce(owner,&ace->SidStart,header->AceFlags))
                throw Hosted::Failure("Filesystem installation is writable by an untrusted identity");
        }
        DWORD type=0,size=0;code=::RegQueryValueExW(key,L"SymbolicLinkValue",nullptr,&type,nullptr,&size);
        if(code!=ERROR_FILE_NOT_FOUND)throw Hosted::Failure("Registry links cannot select a filesystem helper");
    }
    // Walk exact components without following registry links. Retain the
    // trusted ancestors with the leaf; ordinary users cannot replace this chain.
    inline Key Open(std::wstring const& input,bool optional=false,REGSAM rights=KEY_READ|READ_CONTROL)
    {
        std::wstring path=input;std::vector<Key> ancestors;
        constexpr std::wstring_view alias=L"SYSTEM\\CurrentControlSet";
        if(path==alias||path.rfind(std::wstring(alias)+L"\\",0)==0)
        {
            auto select=Open(L"SYSTEM\\Select");DWORD current=0,bytes=sizeof(current);
            auto code=::RegGetValueW(select.Value,nullptr,L"Current",RRF_RT_REG_DWORD,nullptr,&current,&bytes);
            if(code||bytes!=sizeof(current)||!current||current>999)throw Hosted::Failure("Invalid current control set");
            wchar_t name[32]{};::swprintf_s(name,L"SYSTEM\\ControlSet%03lu",current);
            path=std::wstring(name)+path.substr(alias.size());ancestors.push_back(std::move(select));
        }
        if(path.empty()||path.size()>32767||path.front()==L'\\'||path.back()==L'\\'||path.find(L"\\\\")!=path.npos)
            throw Hosted::Failure("Invalid protected registry path",ERROR_INVALID_PARAMETER);
        size_t start=0;
        for(;;)
        {
            auto end=path.find(L'\\',start);auto component=path.substr(start,end==path.npos?end:end-start);
            HKEY parent=ancestors.empty()?HKEY_LOCAL_MACHINE:ancestors.back().Value;
            // SYSTEM\\Select was retained separately; begin the actual path at HKLM.
            if(start==0)parent=HKEY_LOCAL_MACHINE;
            Key next;auto code=::RegOpenKeyExW(parent,component.c_str(),REG_OPTION_OPEN_LINK,
                (end==path.npos?rights:KEY_READ|READ_CONTROL)|KEY_WOW64_64KEY,&next.Value);
            if(optional&&code==ERROR_FILE_NOT_FOUND)return {};
            if(code)throw Hosted::Failure("The protected filesystem installation is unavailable",code);
            TrustedRegistry(next.Value);
            if(end==path.npos){next.Ancestors=std::move(ancestors);return next;}
            if(ancestors.size()>=128)throw Hosted::Failure("Protected registry path exceeds its depth limit");
            ancestors.push_back(std::move(next));start=end+1;
        }
    }
    inline std::wstring Read(Key const& key,wchar_t const* name)
    {
        DWORD size=0;auto code=::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_SZ,nullptr,nullptr,&size);
        if(code||size<sizeof(wchar_t)||size>65536||size%sizeof(wchar_t))throw Hosted::Failure("Invalid protected filesystem setting");
        std::vector<wchar_t> value(size/sizeof(wchar_t));auto capacity=size;
        if(::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_SZ,nullptr,value.data(),&size)||size>capacity||size<sizeof(wchar_t)||size%sizeof(wchar_t)||
            value[size/sizeof(wchar_t)-1]||wcsnlen_s(value.data(),value.size())!=size/sizeof(wchar_t)-1)
            throw Hosted::Failure("Invalid protected filesystem setting");return value.data();
    }
    struct Package
    {
        std::vector<winrt::handle> Guards;
        std::string ManifestDigest;
        WinFsp::GuestProfiles::PinnedExecutable HostPin;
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
            if(!owner||!TrustedSid(owner)||!acl)throw winrt::hresult_access_denied();
            GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceFlags&INHERIT_ONLY_ACE||header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
                auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=ace->Mask;::MapGenericMask(&mask,&mapping);
                if((mask&(FILE_WRITE_DATA|FILE_APPEND_DATA|FILE_WRITE_EA|FILE_WRITE_ATTRIBUTES|DELETE|WRITE_DAC|WRITE_OWNER))&&
                    !TrustedSid(&ace->SidStart))throw winrt::hresult_access_denied();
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
        explicit Package(std::filesystem::path const& directory):HostPin(WinFsp::GuestProfiles(nullptr,(directory/L"NanaBox.exe").wstring()).PinExecutable())
        {
            auto manifest=OpenFile(directory/L"package.json");LARGE_INTEGER size{};winrt::check_bool(::GetFileSizeEx(manifest.get(),&size));
            if(size.QuadPart<=0||size.QuadPart>65536)throw winrt::hresult_invalid_argument();
            std::string text(static_cast<size_t>(size.QuadPart),'\0');DWORD read=0;
            winrt::check_bool(::ReadFile(manifest.get(),text.data(),static_cast<DWORD>(text.size()),&read,nullptr));
            if(read!=text.size())throw winrt::hresult_access_denied();
            LARGE_INTEGER beginning{};winrt::check_bool(::SetFilePointerEx(manifest.get(),beginning,nullptr,FILE_BEGIN));
            ManifestDigest=Digest(manifest.get());
            if(directory.filename()!=L"Host-"+std::wstring(winrt::to_hstring(ManifestDigest)))throw winrt::hresult_access_denied(L"The package identity does not match its manifest.");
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
    inline constexpr wchar_t InstallationParent[]=L"SOFTWARE\\NanaBox";
    inline constexpr wchar_t PendingInstallationValue[]=L"PendingGuestFilesystemInstall";
    inline std::optional<std::wstring> OptionalRead(Key const& key,wchar_t const* name)
    {
        DWORD type=0,bytes=0;auto code=::RegQueryValueExW(key.Value,name,nullptr,&type,nullptr,&bytes);
        if(code==ERROR_FILE_NOT_FOUND)return {};
        if(code)throw Hosted::Failure("Cannot read protected installation state",code);
        return Read(key,name);
    }
    struct Installation
    {
        std::wstring Host,Frontend,Agent,Root,Service,Manifest;
        bool operator==(Installation const& other) const
        {
            return Equal(Host,other.Host)&&Equal(Frontend,other.Frontend)&&Equal(Agent,other.Agent)&&
                Equal(Root,other.Root)&&Equal(Service,other.Service)&&Manifest==other.Manifest;
        }
    };
    inline Installation ParseInstallation(nlohmann::json const& value)
    {
        if(!value.is_object()||value.size()!=7||value.at("Version")!=2)
            throw Hosted::Failure("Invalid installation generation");
        auto text=[&](char const* name){return std::wstring(winrt::to_hstring(value.at(name).get<std::string>()));};
        Installation result{text("Host"),text("Frontend"),text("SessionAgent"),text("RuntimeRoot"),text("RuntimeService"),text("ManifestSHA256")};
        if(result.Service!=L"NanaBox.Runtime"||result.Manifest.size()!=64||
            result.Manifest.find_first_not_of(L"0123456789abcdef")!=result.Manifest.npos)
            throw Hosted::Failure("Invalid installation generation binding");
        for(auto const& path:{result.Host,result.Frontend,result.Agent,result.Root})
            if(path.size()<4||path.size()>16000||path.find_first_of(L"\r\n\"")!=path.npos||path.find(L'\0')!=path.npos||
                path[1]!=L':'||path[2]!=L'\\'||!std::filesystem::path(path).is_absolute()||
                std::filesystem::path(path).lexically_normal()!=std::filesystem::path(path))
                throw Hosted::Failure("Invalid installation path");
        auto directory=std::filesystem::path(result.Host).parent_path();
        if(directory.filename()!=L"Host-"+result.Manifest||std::filesystem::path(result.Host).filename()!=L"NanaBox.exe"||
            std::filesystem::path(result.Frontend)!=directory/L"nanabox-plan9-winfsp.exe"||
            std::filesystem::path(result.Agent)!=directory/L"NanaBox.GuestFilesystem.Session.exe")
            throw Hosted::Failure("Invalid installation package binding");
        return result;
    }
    inline std::optional<nlohmann::json> PendingInstallation()
    {
        auto parent=Open(InstallationParent,true);if(!parent.Value)return {};
        auto text=OptionalRead(parent,PendingInstallationValue);if(!text)return {};
        auto journal=nlohmann::json::parse(winrt::to_string(*text));
        if(!journal.is_object()||((journal.at("Version")==1&&journal.size()!=5)||(journal.at("Version")==2&&journal.size()!=6)||(journal.at("Version")!=1&&journal.at("Version")!=2))||!journal.at("PreviousAgent").is_string()||!journal.at("ProviderPreviouslyPresent").is_boolean()||!journal.at("RecoverableKeys").is_array()||journal.at("RecoverableKeys").size()>6)
            throw Hosted::Failure("Invalid installation recovery journal");
        (void)ParseInstallation(journal.at("Candidate"));
        wchar_t classText[39]{};if(!::StringFromGUID2(ClassId,classText,ARRAYSIZE(classText)))throw Hosted::Failure("Invalid installation class");
        auto classPath=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+classText;
        std::vector<std::wstring> allowed{InstallationRoot,classPath,classPath+L"\\LocalServer32",
            std::wstring(L"SOFTWARE\\Classes\\AppID\\")+classText,
            L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace",
            L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace\\NetworkProvider"};
        std::vector<std::wstring> seen;
        for(auto const& item:journal.at("RecoverableKeys"))
        {
            if(!item.is_string())throw Hosted::Failure("Invalid installation recovery key");
            std::wstring path(winrt::to_hstring(item.get<std::string>()));
            auto matches=[&](auto const& other){return Equal(path,other);};
            if(std::none_of(allowed.begin(),allowed.end(),matches)||std::any_of(seen.begin(),seen.end(),matches))
                throw Hosted::Failure("Invalid installation recovery key");
            seen.push_back(std::move(path));
        }
        auto previous=journal.at("PreviousAgent").get<std::string>();
        if(previous.size()>16000||previous.find_first_of("\r\n\"")!=previous.npos||previous.find('\0')!=previous.npos)
            throw Hosted::Failure("Invalid previous installation agent");
        return journal;
    }
    inline bool UninstallPending(Key const& key)
    {
        DWORD value=0,bytes=sizeof(value);auto code=::RegGetValueW(key.Value,nullptr,L"Uninstalling",RRF_RT_REG_DWORD,nullptr,&value,&bytes);
        if(code==ERROR_FILE_NOT_FOUND)return false;
        if(code||bytes!=sizeof(value)||value!=1)throw Hosted::Failure("Invalid host removal state");
        return true;
    }
    inline Installation Installed(bool recovery=false,bool uninstallRecovery=false)
    {
        auto pending=PendingInstallation();
        if(pending)
        {
            if(recovery)return ParseInstallation(pending->at("Candidate"));
            throw Hosted::Failure("Host support installation requires recovery",ERROR_RETRY);
        }
        auto key=Open(InstallationRoot);
        auto removing=UninstallPending(key);
        if(removing&&!uninstallRecovery)throw Hosted::Failure("Host support removal requires recovery",ERROR_RETRY);
        auto uninstall=Open(std::wstring(InstallationRoot)+L"\\Maintenance",true);
        if(uninstall.Value)
        {
            if(Read(uninstall,L"NanaBoxOwner")!=InstallationOwner)throw Hosted::Failure("Foreign maintenance journal");
            if(!uninstallRecovery)throw Hosted::Failure("Host support removal requires recovery",ERROR_RETRY);
        }
        if(Read(key,L"NanaBoxOwner")!=InstallationOwner)throw Hosted::Failure("Foreign host support installation");
        Installation result;auto active=OptionalRead(key,L"ActiveInstallation");
        if(active)result=ParseInstallation(nlohmann::json::parse(winrt::to_string(*active)));
        else result={Read(key,L"Host"),Read(key,L"Frontend"),Read(key,L"SessionAgent"),Read(key,L"RuntimeRoot"),Read(key,L"RuntimeService"),L""};
        if(result.Service!=L"NanaBox.Runtime"||PendingInstallation()||OptionalRead(key,L"ActiveInstallation")!=active||UninstallPending(key)!=removing)throw Hosted::Failure("Host support installation changed",ERROR_RETRY);
        return result;
    }
    inline Installation RequireActiveAgent()
    {
        auto installation=Installed();
        if(!Equal(installation.Agent,Hosted::Image(::GetCurrentProcess())))
            throw Hosted::Failure("The desktop agent belongs to another installation generation",ERROR_RETRY);
        return installation;
    }
    inline std::wstring Account()
    {
        Hosted::Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify filesystem session");
        return Hosted::Sid(token.Value);
    }
    inline void OrdinaryDesktop()
    {
        WinFsp::Launcher::RequireDecoderContext();Hosted::Handle token,thread;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw Hosted::Failure("The filesystem session cannot impersonate callers");
        if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify filesystem session");
        DWORD app=0,session=0,bytes=0;
        if(::IsTokenRestricted(token.Value)||!::GetTokenInformation(token.Value,TokenIsAppContainer,&app,sizeof(app),&bytes)||app||
            !::GetTokenInformation(token.Value,TokenSessionId,&session,sizeof(session),&bytes)||!session)
            throw Hosted::Failure("An ordinary interactive filesystem session is required");
    }
    inline WinFsp::GuestProfiles::PinnedLibrary PinRegisteredWinFspLibrary(
        std::wstring const& directory,std::wstring const& binary)
    {
        namespace fs=std::filesystem;
        if(binary!=L"winfsp-x64.dll"&&binary!=L"winfsp-a64.dll")
            throw Hosted::Failure("Unexpected WinFsp runtime architecture",ERROR_INVALID_PARAMETER);
        auto finalName=[](HANDLE handle)
        {
            std::vector<wchar_t> value(32768);
            auto size=::GetFinalPathNameByHandleW(handle,value.data(),static_cast<DWORD>(value.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
            if(!size||size>=value.size())throw Hosted::Failure("Cannot resolve the registered WinFsp image",size ? ERROR_FILENAME_EXCED_RANGE : ::GetLastError());
            std::wstring result(value.data(),size);
            if(result.size()<7||result.compare(0,4,LR"(\\?\)")||result[5]!=L':'||result[6]!=L'\\')
                throw Hosted::Failure("The WinFsp installation must resolve to a local volume");
            result.erase(0,4);return result;
        };
        auto open=[](fs::path const& path,bool directory)
        {
            Hosted::Handle result(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
            if(result.Value==INVALID_HANDLE_VALUE)throw Hosted::Failure("Cannot open the registered WinFsp image",::GetLastError());
            FILE_ATTRIBUTE_TAG_INFO info{};
            if(!::GetFileInformationByHandleEx(result.Value,FileAttributeTagInfo,&info,sizeof(info)))
                throw Hosted::Failure("Cannot inspect the registered WinFsp image",::GetLastError());
            if((info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||directory!=!!(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY))
                throw Hosted::Failure("Unsafe registered WinFsp image");
            return result;
        };
        auto rootPath=fs::path(directory).lexically_normal();
        if(directory.size()<3||directory.size()>32700||directory.find(L'\0')!=std::wstring::npos||
            !((directory[0]>=L'A'&&directory[0]<=L'Z')||(directory[0]>=L'a'&&directory[0]<=L'z'))||
            directory[1]!=L':'||directory[2]!=L'\\'||!rootPath.is_absolute()||
            ::GetDriveTypeW(rootPath.root_path().c_str())!=DRIVE_FIXED)
            throw Hosted::Failure("A registered local fixed-volume WinFsp installation is required");
        auto root=open(rootPath,true);
        auto rootName=finalName(root.Value);while(rootName.size()>3&&rootName.back()==L'\\')rootName.pop_back();
        // WinFsp's official installer uses bin -> SxS/sxs.<identity>/bin.
        // Open the leaf without following a leaf reparse point, then pin the
        // direct target and every ancestor using the unchanged strict policy.
        auto image=open(rootPath/L"bin"/binary,false);auto resolved=finalName(image.Value);
        auto legacy=(fs::path(rootName)/L"bin"/binary).wstring();
        if(!Equal(resolved,legacy))
        {
            auto prefix=rootName+L"\\";
            if(resolved.size()<=prefix.size()||!Equal(std::wstring_view(resolved).substr(0,prefix.size()),prefix))
                throw Hosted::Failure("The WinFsp image resolves outside its installation");
            std::vector<std::wstring> parts;
            for(auto const& part:fs::path(resolved.substr(prefix.size())))parts.push_back(part.wstring());
            if(parts.size()!=4||!Equal(parts[0],L"SxS")||!Equal(parts[2],L"bin")||!Equal(parts[3],binary)||
                parts[1].size()<=4||parts[1].size()>36||!Equal(std::wstring_view(parts[1]).substr(0,4),L"sxs."))
                throw Hosted::Failure("Unexpected WinFsp side-by-side image layout");
            for(auto ch:std::wstring_view(parts[1]).substr(4))
                if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'A'&&ch<=L'Z')||(ch>=L'a'&&ch<=L'z')||ch==L'_'||ch==L'-'))
                    throw Hosted::Failure("Invalid WinFsp side-by-side image identity");
        }
        return WinFsp::GuestProfiles(nullptr,resolved).PinLibrary();
    }
    inline HMODULE WinFspModule()
    {
        static std::once_flag once;static HMODULE module=nullptr;
        static std::optional<WinFsp::GuestProfiles::PinnedLibrary> pin;
        std::call_once(once,[&]()
        {
            auto root=Open(L"SOFTWARE\\WOW6432Node\\WinFsp");auto directory=Read(root,L"InstallDir");
#if defined(_M_ARM64)
            auto guard=PinRegisteredWinFspLibrary(directory,L"winfsp-a64.dll");
#else
            auto guard=PinRegisteredWinFspLibrary(directory,L"winfsp-x64.dll");
#endif
            auto const& path=guard.Path();
            auto value=::LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!value)throw Hosted::Failure("The installed WinFsp runtime could not load",::GetLastError());
            wchar_t actual[32768]{};auto count=::GetModuleFileNameW(value,actual,ARRAYSIZE(actual));
            if(!count||count==ARRAYSIZE(actual)||!Equal(actual,path)){::FreeLibrary(value);throw Hosted::Failure("Unexpected WinFsp runtime image");}
            pin.emplace(std::move(guard));module=value;
        });return module;
    }
    struct Mapping {std::wstring Profile,Instance;};
    inline std::optional<Mapping> FindMapping(std::wstring const& user,std::wstring_view managed)
    {
        auto id=Hosted::Guid(managed);auto root=Open(MappingRoot,true);if(!root.Value)return {};
        if(Read(root,L"NanaBoxOwner")!=MappingOwner)throw Hosted::Failure("Foreign filesystem namespace mapping root");
        auto path=std::wstring(MappingRoot)+L"\\"+user;auto account=Open(path,true);if(!account.Value)return {};
        auto key=Open(path+L"\\"+id,true);if(!key.Value)return {};
        if(Read(key,L"NanaBoxOwner")!=MappingOwner)throw Hosted::Failure("Foreign filesystem namespace mapping");
        return Mapping{Hosted::Guid(Read(key,L"Profile")),Hosted::Guid(Read(key,L"Instance"))};
    }
    inline Mapping CurrentMapping(std::wstring_view managed)
    {auto result=FindMapping(Account(),managed);if(!result)throw Hosted::Failure("Approve and provision guest files through NanaBox settings first",ERROR_NOT_FOUND);return *result;}
    inline void Start(Mapping const& mapping)
    {
        OrdinaryDesktop();auto module=WinFspModule();
        auto executable=WinFsp::GuestProfiles::HostedExecutable(mapping.Profile,WinFsp::HostedProfileRole::Bootstrap);
        auto pin=WinFsp::GuestProfiles(module,executable).PinExecutable();
        auto name=WinFsp::GuestProfiles::HostedClassName(mapping.Profile,WinFsp::HostedProfileRole::Bootstrap),instance=mapping.Instance;
        using Function=LONG(*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        auto call=reinterpret_cast<Function>(::GetProcAddress(module,"FspLaunchStartEx"));if(!call)throw Hosted::Failure("WinFsp Launch start is unavailable",ERROR_PROC_NOT_FOUND);
        std::wstring mount=L"*";PWSTR args[]{mount.data(),instance.data()};ULONG error=0;
        auto status=call(name.data(),instance.data(),2,args,FALSE,TRUE,&error);if(status<0||error)throw WinFsp::LauncherError(status,error);
    }
}
