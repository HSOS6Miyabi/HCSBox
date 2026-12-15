// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ColdStartInputPolicy.h"
#include "ColdStartAclReceipt.h"
#include "CheckpointDiskConsolidation.h"
#include "CheckpointArtifactConfiguration.h"
#include "ScsiTopology.h"
#include "ConfigurationManager.h"
#include <sddl.h>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <set>

namespace NanaBox::DelegatedColdStart
{
namespace Fs=std::filesystem;
inline bool SamePath(std::wstring const& a,std::wstring const& b)
{return ::CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;}
struct NativePathOrder
{
    bool operator()(std::wstring const& a,std::wstring const& b)const
    {return ::CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;}
};
inline bool PlainDrivePath(std::wstring const& p)
{
    if(p.size()<3||p.size()>8192||p[1]!=L':'||p[2]!=L'\\'||
        !((p[0]>=L'A'&&p[0]<=L'Z')||(p[0]>=L'a'&&p[0]<=L'z')))return false;
    for(std::size_t start=3;start<p.size();)
    {
        auto end=p.find(L'\\',start);if(end==p.npos)end=p.size();
        if(end==start||(end+1==p.size())||p[start]==L' '||p[end-1]==L' '||p[end-1]==L'.')return false;
        for(auto i=start;i<end;++i)
            if(p[i]<32||p[i]==L':'||p[i]==L'/'||p[i]==L'*'||p[i]==L'?'||p[i]==L'<'||
                p[i]==L'>'||p[i]==L'"'||p[i]==L'|')return false;
        start=end+1;
    }
    return true;
}
inline std::wstring LocalVolumeLocator(std::wstring const& raw)
{
    // MS-VHDX volume_path is legitimate and often accompanies a relative
    // locator. Translate it only to a verified fixed local drive root.
    RequireReference(raw.size()>49&&raw[47]==L'}'&&raw[48]==L'\\');
    auto id=raw.substr(11,36);
    for(std::size_t i=0;i<id.size();++i)
    {
        auto c=id[i];
        if(i==8||i==13||i==18||i==23)RequireReference(c==L'-');
        else RequireReference((c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')||(c>=L'A'&&c<=L'F'));
    }
    auto volume=raw.substr(0,49);
    std::wstring mounts(32768,L'\0');DWORD required=0;
    winrt::check_bool(::GetVolumePathNamesForVolumeNameW(volume.c_str(),mounts.data(),
        static_cast<DWORD>(mounts.size()),&required));
    RequireReference(required&&required<=mounts.size());mounts.resize(required);
    std::optional<std::wstring> chosen;
    for(auto const& mount:DecodeLocators(mounts,false))
    {
        if(mount.size()!=3||!PlainDrivePath(mount)||::GetDriveTypeW(mount.c_str())!=DRIVE_FIXED)continue;
        wchar_t named[64]{};
        winrt::check_bool(::GetVolumeNameForVolumeMountPointW(mount.c_str(),named,ARRAYSIZE(named)));
        RequireReference(SamePath(volume,named));
        // A multiply-mounted volume must not pick an arbitrary namespace.
        RequireReference(!chosen.has_value());chosen=mount;
    }
    RequireReference(chosen.has_value());
    return *chosen+raw.substr(49);
}
inline std::wstring ResolveInput(std::wstring value,std::wstring const& base,bool locator=false)
{
    // Recognize only documented local provider locator forms.
    if(locator&&value.size()>=11&&::_wcsnicmp(value.c_str(),L"\\\\?\\Volume{",11)==0)value=LocalVolumeLocator(value);
    else if(locator&&value.rfind(L"\\\\?\\",0)==0&&value.size()>=7&&value[5]==L':'&&value[6]==L'\\')value.erase(0,4);
    auto path=Fs::path(value);
    RequireReference(!value.empty()&&value.find(L'\0')==value.npos&&value.find(L'/')==value.npos&&
        (path.is_absolute()||(!path.has_root_name()&&!path.has_root_directory())));
    if(!path.is_absolute())path=Fs::path(base)/path;
    auto exact=path.lexically_normal().wstring();
    RequireReference(exact.size()>3&&PlainDrivePath(exact)&&::GetDriveTypeW(exact.substr(0,3).c_str())==DRIVE_FIXED);
    return exact;
}

class InputHandles
{
    struct Security
    {
        std::vector<BYTE> Owner,Acl,VmWriter;
        AclEvidence::Descriptor Evidence;
        bool operator==(Security const&)const=default;
    };
    struct Entry
    {
        ReferenceRole Role;
        std::vector<winrt::handle> Ancestors;
        winrt::handle File,Freeze;
        FileIdentity Id;
        Security Acl;
        bool Missing=false,Granted=false,Reused=false;
        std::optional<AclEvidence::Binding> Bound;
        std::wstring AbsentName;
    };
    std::map<std::wstring,Entry,NativePathOrder> Files;
    std::vector<BYTE> NativeVmWriter;
    std::map<std::wstring,Reference,NativePathOrder> Planned;
    AclEvidence::Journal* Authority=nullptr;
    static std::string Hex(BYTE const* data,std::size_t size)
    {
        constexpr char hex[]="0123456789abcdef";std::string output;output.reserve(size*2);
        for(std::size_t i=0;i<size;++i){auto b=data[i];output+=hex[b>>4];output+=hex[b&15];}
        return output;
    }
    void RememberWriter(std::vector<BYTE> const& vm)
    {
        if(vm.empty())return;
        RequireReference(NativeVmWriter.empty()||NativeVmWriter==vm);NativeVmWriter=vm;
    }
    static Security CheckAcl(HANDLE file,bool directory,bool terminal,bool afterGrant=false)
    {
        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR raw=nullptr;
        winrt::check_win32(::GetSecurityInfo(file,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,nullptr,&acl,nullptr,&raw));
        struct Free{void* Value;~Free(){if(Value)::LocalFree(Value);}} descriptor{raw};
        PSID installer=nullptr;
        winrt::check_bool(::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer));
        Free installerSid{installer};
        auto trusted=[&](PSID sid)
        {
            return sid&&::IsValidSid(sid)&&(CheckpointArtifacts::Trusted(sid)||::EqualSid(sid,installer));
        };
        if(!trusted(owner)||!acl||!::IsValidAcl(acl))
            throw winrt::hresult_access_denied(L"Cold-start storage needs administrator-owned files and directories.");
        ACCESS_MASK prohibited=DELETE|WRITE_DAC|WRITE_OWNER|FILE_WRITE_DATA|FILE_WRITE_EA|FILE_WRITE_ATTRIBUTES|FILE_DELETE_CHILD;
        if(!directory||terminal)prohibited|=FILE_APPEND_DATA;
        GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
        std::vector<BYTE> vmWriter;
        std::vector<AclEvidence::Ace> aces;
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* ace=nullptr;winrt::check_bool(::GetAce(acl,i,&ace));
            auto header=static_cast<ACE_HEADER const*>(ace);
            auto bytes=reinterpret_cast<BYTE const*>(ace);
            AclEvidence::Ace record{Hex(bytes,header->AceSize),{},0,false};
            if(header->AceType==ACCESS_DENIED_ACE_TYPE||(header->AceFlags&INHERIT_ONLY_ACE))
            {aces.push_back(std::move(record));continue;}
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
            auto allow=static_cast<ACCESS_ALLOWED_ACE*>(ace);auto mask=allow->Mask;
            auto offset=offsetof(ACCESS_ALLOWED_ACE,SidStart);
            RequireReference(header->AceSize>=offset+::GetSidLengthRequired(0));
            auto sid=&allow->SidStart;auto count=*::GetSidSubAuthorityCount(sid);auto length=::GetSidLengthRequired(count);
            RequireReference(header->AceSize>=offset+length&&::IsValidSid(sid));
            ::MapGenericMask(&mask,&mapping);
            SID_IDENTIFIER_AUTHORITY nt=SECURITY_NT_AUTHORITY;
            bool vmSid=!directory&&count==6&&
                !std::memcmp(::GetSidIdentifierAuthority(sid),&nt,sizeof(nt))&&
                *::GetSidSubAuthority(sid,0)==83&&*::GetSidSubAuthority(sid,1)==1;
            record.Mask=allow->Mask;record.Sid=Hex(reinterpret_cast<BYTE const*>(sid),length);
            record.VmAllow=vmSid&&header->AceFlags==0&&header->AceSize==offset+length;
            bool account=afterGrant&&record.VmAllow;
            aces.push_back(std::move(record));
            // A provider-added VM SID is allowed only after our known native
            // grant on this pinned file, not at initial admission. The
            // complete resulting ACL is retained and compared before Create.
            if((mask&prohibited)&&!trusted(sid))
            {
                if(!account)throw winrt::hresult_access_denied(L"Cold-start storage has an untrusted writer.");
                auto sidBytes=reinterpret_cast<BYTE const*>(sid);
                std::vector<BYTE> exact(sidBytes,sidBytes+::GetLengthSid(sid));
                RequireReference(vmWriter.empty()||vmWriter==exact);vmWriter=std::move(exact);
            }
        }
        ACL_SIZE_INFORMATION size{};
        winrt::check_bool(::GetAclInformation(acl,&size,sizeof(size),AclSizeInformation));
        auto a=reinterpret_cast<BYTE const*>(acl),o=reinterpret_cast<BYTE const*>(owner);
        SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision=0;
        winrt::check_bool(::GetSecurityDescriptorControl(raw,&control,&revision));
        auto flags=static_cast<std::uint32_t>(control&(SE_DACL_PRESENT|SE_DACL_DEFAULTED|SE_DACL_PROTECTED|
            SE_DACL_AUTO_INHERIT_REQ|SE_DACL_AUTO_INHERITED));
        AclEvidence::Descriptor evidence{Hex(o,::GetLengthSid(owner)),Hex(a,size.AclBytesInUse),flags,
            acl->AclRevision,std::move(aces)};
        return {std::vector<BYTE>(o,o+::GetLengthSid(owner)),std::vector<BYTE>(a,a+size.AclBytesInUse),
            std::move(vmWriter),std::move(evidence)};
    }
    static void ExactHandle(HANDLE h,std::wstring const& path,bool directory)
    {
        FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO st{};
        winrt::check_bool(::GetFileInformationByHandleEx(h,FileAttributeTagInfo,&tag,sizeof(tag)));
        winrt::check_bool(::GetFileInformationByHandleEx(h,FileStandardInfo,&st,sizeof(st)));
        if((tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||st.DeletePending||(st.Directory!=0)!=directory||
            (!directory&&st.NumberOfLinks!=1))throw winrt::hresult_access_denied();
        std::wstring final(32768,L'\0');
        auto length=::GetFinalPathNameByHandleW(h,final.data(),static_cast<DWORD>(final.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!length||length>=final.size())throw winrt::hresult_access_denied();
        final.resize(length);
        if(!SamePath(final,L"\\\\?\\"+path))throw winrt::hresult_access_denied();
    }
    static FileIdentity Identify(HANDLE h)
    {
        auto info=CheckpointArtifacts::Inspect(h);return {std::move(info.Identity),info.Creation};
    }
    static winrt::handle OpenDiskInfo(std::wstring const& path)
    {
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN,VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN};
        OPEN_VIRTUAL_DISK_PARAMETERS p{};p.Version=OPEN_VIRTUAL_DISK_VERSION_2;
        p.Version2.GetInfoOnly=TRUE;p.Version2.ReadOnly=TRUE;
        HANDLE raw=nullptr;winrt::check_win32(::OpenVirtualDisk(&type,path.c_str(),VIRTUAL_DISK_ACCESS_NONE,
            OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS,&p,&raw));return winrt::handle(raw);
    }
    static std::vector<std::wstring> ReadLocators(HANDLE h)
    {
        ULONG wanted=sizeof(GET_VIRTUAL_DISK_INFO)+2048;
        for(unsigned attempt=0;attempt<4;++attempt)
        {
            if(wanted<sizeof(GET_VIRTUAL_DISK_INFO)||wanted>65536)throw winrt::hresult_invalid_argument();
            std::vector<std::uint64_t> data((wanted+7)/8);
            auto info=reinterpret_cast<GET_VIRTUAL_DISK_INFO*>(data.data());
            info->Version=GET_VIRTUAL_DISK_INFO_PARENT_LOCATION;
            auto size=static_cast<ULONG>(data.size()*sizeof(data.front()));wanted=size;ULONG used=0;
            auto status=::GetVirtualDiskInformation(h,&wanted,info,&used);
            if(status==ERROR_INSUFFICIENT_BUFFER)continue;
            winrt::check_win32(status);
            auto buffer=info->ParentLocation.ParentLocationBuffer;
            auto offset=static_cast<ULONG>(reinterpret_cast<BYTE const*>(buffer)-reinterpret_cast<BYTE const*>(info));
            RequireReference(used<=size&&used>offset&&(used-offset)%sizeof(wchar_t)==0);
            return DecodeLocators(std::wstring_view(buffer,(used-offset)/sizeof(wchar_t)),info->ParentLocation.ParentResolved!=0);
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
    }
public:
    void BindAuthority(AclEvidence::Journal& receipt,std::vector<Reference> const& references)
    {
        RequireReference(!Authority&&Files.empty());Authority=&receipt;
        for(auto const& r:references)RequireReference(Planned.emplace(r.Path,r).second);
    }
    std::optional<FileIdentity> Pin(std::wstring const& path,ReferenceRole role,bool mayBeAbsent)
    {
        if(auto it=Files.find(path);it!=Files.end())
        {
            RequireReference(it->second.Role==role);
            if(it->second.Missing){RequireReference(mayBeAbsent);return std::nullopt;}
            return it->second.Id;
        }
        RequireReference(Files.size()<MaxInputs&&path.size()>3&&PlainDrivePath(path));
        Entry entry{};entry.Role=role;
        for(std::size_t end=3;;)
        {
            bool leaf=end==path.size();auto prefix=path.substr(0,end);
            winrt::handle h(::CreateFileW(prefix.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(h.get()==INVALID_HANDLE_VALUE)
            {
                auto error=::GetLastError();
                if(mayBeAbsent&&!entry.Ancestors.empty()&&(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND))
                {
                    (void)CheckAcl(entry.Ancestors.back().get(),true,true);
                    entry.Missing=true;entry.AbsentName=prefix;Files.emplace(path,std::move(entry));return std::nullopt;
                }
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
            ExactHandle(h.get(),prefix,!leaf);
            auto plan=Planned.find(path);
            auto durable=leaf&&Authority&&plan!=Planned.end()&&Authority->HasRecord(winrt::to_string(path));
            auto a=CheckAcl(h.get(),!leaf,leaf,durable);
            if(leaf)
            {
                entry.Id=Identify(h.get());
                if(Authority&&plan!=Planned.end()&&
                    (role==ReferenceRole::Disk||role==ReferenceRole::Optical||role==ReferenceRole::Vmgs||role==ReferenceRole::Vmrs))
                {
                    entry.Bound=AclEvidence::Binding{winrt::to_string(path),entry.Id.FileId,plan->second.Controller,
                        entry.Id.Creation,role,plan->second.Lun};
                    entry.Reused=Authority->Reuse(*entry.Bound,a.Evidence,Hex(a.VmWriter.data(),a.VmWriter.size()));
                    RequireReference(!durable||entry.Reused);
                    RememberWriter(a.VmWriter);
                }
                else RequireReference(!durable);
                entry.Acl=std::move(a);entry.File=std::move(h);break;
            }
            entry.Ancestors.push_back(std::move(h));RequireReference(entry.Ancestors.size()<=128);
            auto next=path.find(L'\\',end==3?end:end+1);end=next==path.npos?path.size():next;
        }
        // Freeze while parsing VHD metadata and up to native-create submission.
        // The independent attribute handle keeps the same name pinned after
        // write sharing is allowed for HCS's runtime/virtual-disk writer.
        entry.Freeze.attach(::CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(entry.Freeze.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        ExactHandle(entry.Freeze.get(),path,false);
        RequireReference(entry.Id==Identify(entry.File.get())&&entry.Id==Identify(entry.Freeze.get())&&
            entry.Acl==CheckAcl(entry.File.get(),false,true,entry.Reused));
        auto id=entry.Id;Files.emplace(path,std::move(entry));return id;
    }

    Metadata Disk(std::wstring const& path)
    {
        auto const& f=Files.at(path);RequireReference(!f.Missing);
        auto disk=OpenDiskInfo(path);
        auto type=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE).VirtualStorageType.DeviceId;
        RequireReference(type==VIRTUAL_STORAGE_TYPE_DEVICE_VHD||type==VIRTUAL_STORAGE_TYPE_DEVICE_VHDX);
        auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
        RequireReference(subtype==2||subtype==3||subtype==4);
        auto id=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_IDENTIFIER).Identifier);
        RequireReference(id!=winrt::guid{});
        Metadata result{subtype==2?DiskSubtype::Fixed:subtype==3?DiskSubtype::Dynamic:DiskSubtype::Differencing,
            winrt::to_string(::FromGuid(id)),{},{}};
        if(subtype==4)
        {
            auto parent=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            RequireReference(parent!=winrt::guid{});
            result.ParentIdentifier=winrt::to_string(::FromGuid(parent));result.Candidates=ReadLocators(disk.get());
        }
        return result;
    }
    std::wstring Locator(std::wstring const& child,std::wstring const& raw)const
    {return ResolveInput(raw,Fs::path(child).parent_path().wstring(),true);}
    FileIdentity ProviderParent(std::wstring const& child)
    {
        auto disk=CheckpointConsolidation::Open(child);
        auto provider=Locator(child,CheckpointConsolidation::Parent(disk.get()));
        auto found=Files.find(provider);
        RequireReference(found!=Files.end()&&!found->second.Missing&&found->second.Role==ReferenceRole::Parent);
        ExactHandle(found->second.File.get(),provider,false);
        return Identify(found->second.File.get());
    }
    void Verify()const
    {
        for(auto const& [path,e]:Files)
        {
            if(e.Missing)
            {
                auto attrs=::GetFileAttributesW(e.AbsentName.c_str());
                if(attrs!=INVALID_FILE_ATTRIBUTES)throw winrt::hresult_access_denied();
                auto error=::GetLastError();
                if(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
                continue;
            }
            ExactHandle(e.File.get(),path,false);
            RequireReference(Identify(e.File.get())==e.Id&&CheckAcl(e.File.get(),false,true,e.Granted||e.Reused)==e.Acl);
        }
    }
    template<class GrantCall>
    void Grant(std::wstring const& path,ReferenceRole role,GrantCall const& native)
    {
        auto& e=Files.at(path);
        RequireReference(e.Role==role&&!e.Missing&&!e.Granted&&
            (role==ReferenceRole::Disk||role==ReferenceRole::Optical||role==ReferenceRole::Vmgs||role==ReferenceRole::Vmrs));
        ExactHandle(e.File.get(),path,false);
        RequireReference(Authority&&e.Bound.has_value()&&Identify(e.File.get())==e.Id&&
            CheckAcl(e.File.get(),false,true,e.Reused)==e.Acl);
        if(e.Reused)
        {
            RequireReference(Authority->Reuse(*e.Bound,e.Acl.Evidence,Hex(e.Acl.VmWriter.data(),e.Acl.VmWriter.size())));
            e.Granted=true;return;
        }
        Authority->Begin(*e.Bound,e.Acl.Evidence); // flush intent before invoking the documented native ACL writer
        native(path);
        ExactHandle(e.File.get(),path,false);
        RequireReference(Identify(e.File.get())==e.Id);
        auto actual=CheckAcl(e.File.get(),false,true,true);
        RequireReference(actual.Owner==e.Acl.Owner);
        RememberWriter(actual.VmWriter);
        Authority->Confirm(*e.Bound,e.Acl.Evidence,actual.Evidence,Hex(actual.VmWriter.data(),actual.VmWriter.size()));
        e.Acl=std::move(actual);e.Granted=true;
    }
    void OpenWriterWindow()
    {
        Verify();
        for(auto& [path,e]:Files)
        {
            (void)path;if(e.Missing)continue;
            if(e.Role==ReferenceRole::Optical||!ReadOnly(e.Role))RequireReference(e.Granted);
            if(!ReadOnly(e.Role))e.Freeze.close();
        }
    }
};
}
