// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowUtilityVmConfiguration.h"
#include "HcsLayerStore.h"
#include "HcsLayerBaseOSGuard.h"
#include <filesystem>

namespace NanaBox::WcowCreator
{
// All source/destination components are held without delete sharing. Files
// copied from the immutable owned layer additionally deny write sharing.
// No hardlinks, sparse clones, production VM disks or caller paths are used.
class Assets
{
    struct Node {std::filesystem::path Relative;winrt::handle Pin;Json Identity;bool Directory;};
    std::vector<Node> Source,Target;
    winrt::handle LayerPin,AssetPin;
    std::filesystem::path Root,Boot,Scratch;
    Json Record;
    static Json Identity(HANDLE handle,bool directory)
    {
        FILE_ID_INFO id{};FILE_STANDARD_INFO standard{};FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_BASIC_INFO basic{};
        winrt::check_bool(::GetFileInformationByHandleEx(handle,FileIdInfo,&id,sizeof(id)));
        winrt::check_bool(::GetFileInformationByHandleEx(handle,FileStandardInfo,&standard,sizeof(standard)));
        winrt::check_bool(::GetFileInformationByHandleEx(handle,FileAttributeTagInfo,&attributes,sizeof(attributes)));
        winrt::check_bool(::GetFileInformationByHandleEx(handle,FileBasicInfo,&basic,sizeof(basic)));
        if(bool(standard.Directory)!=directory||standard.DeletePending||
            (attributes.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_ENCRYPTED))||
            (!directory&&standard.EndOfFile.QuadPart<0))throw winrt::hresult_access_denied();
        constexpr char hex[]="0123456789abcdef";std::string text;
        for(auto byte:id.FileId.Identifier){text+=hex[byte>>4];text+=hex[byte&15];}
        return {{"Volume",id.VolumeSerialNumber},{"FileId",text},{"Size",standard.EndOfFile.QuadPart},
            {"LastWrite",directory?0:basic.LastWriteTime.QuadPart},{"Directory",directory}};
    }
    static Node Pin(std::filesystem::path const& root,std::filesystem::path const& relative,bool directory,bool writable=false)
    {
        auto path=root/relative;
        auto acl=RuntimeStorage::RequireProtectedStorage(path);
        winrt::handle pin(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL,
            FILE_SHARE_READ|(directory||writable?FILE_SHARE_WRITE:0),nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr));
        if(pin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        auto identity=Identity(pin.get(),directory);
        return {relative,std::move(pin),std::move(identity),directory};
    }
    static void Directory(std::filesystem::path const& path)
    {
        CheckpointArtifacts::CreationSecurity security;
        winrt::check_bool(::CreateDirectoryW(path.c_str(),&security.Attributes));
    }
    static void Copy(HANDLE source,std::filesystem::path const& destination)
    {
        CheckpointArtifacts::CreationSecurity security;
        winrt::handle target(::CreateFileW(destination.c_str(),GENERIC_WRITE,0,&security.Attributes,
            CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(target.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        LARGE_INTEGER zero{};winrt::check_bool(::SetFilePointerEx(source,zero,nullptr,FILE_BEGIN));
        std::vector<BYTE> bytes(1024*1024);DWORD read=0;
        for(;;)
        {
            winrt::check_bool(::ReadFile(source,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr));
            if(!read)break;
            for(DWORD offset=0;offset<read;)
            {DWORD wrote=0;winrt::check_bool(::WriteFile(target.get(),bytes.data()+offset,read-offset,&wrote,nullptr));
                if(!wrote)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));offset+=wrote;}
        }
        winrt::check_bool(::FlushFileBuffers(target.get()));
    }
    void Commit(HcsLayers::Store& store,char const* phase)
    {
        auto path=store.RootPath()/winrt::to_hstring("wcow-assets."+Record.at("AssetId").get<std::string>()+".json").c_str();
        auto revision=Record.at("Revision").get<std::uint64_t>();
        if(revision)
        {
            auto previous=Json::parse(RuntimeStorage::ReadProtectedText(path,16*1024*1024));
            if(previous.at("Revision")!=revision||previous.at("AssetId")!=Record.at("AssetId")||
                previous.at("KernelId")!=Record.at("KernelId"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        }
        else
        {
            if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
            if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
        }
        Record=AdvanceAsset(Record,phase,[&](Json const& next,std::uint64_t expected)
        {
            if(expected!=revision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            store.WriteMetadata(path,next);
            if(Json::parse(RuntimeStorage::ReadProtectedText(path,16*1024*1024))!=next)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        });
    }
public:
    Assets(HcsLayers::Store& store,Configuration const& configuration,std::string const& kernel,
        std::string const& managed,std::string const& ownerSid)
    {
        if(!configuration.Configured||CanonicalNativeCheckpointId(kernel)!=kernel||ownerSid.empty()||ownerSid=="S-1-5-18")
            throw winrt::hresult_access_denied();
        auto catalog=store.Read();bool found=false;
        for(auto const& row:catalog.Snapshot().at("Layers"))if(row.at("Id")==configuration.BaseLayerId)
        {if(row.at("Kind")!="ReadOnly"||row.at("Phase")!="Ready")throw winrt::hresult_access_denied();found=true;}
        if(!found)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        HcsLayers::RequireBaseOSLayerReadable(store,configuration.BaseLayerId);
        LayerPin=store.PinOwnedDirectory(store.ReadWitness(configuration.BaseLayerId));
        auto layer=store.LayerPath(configuration.BaseLayerId);auto utility=layer/L"UtilityVM";
        Source.push_back(Pin(layer,L"UtilityVM",true));Source.push_back(Pin(utility,L"Files",true));
        // Walk without following links; every enumerated node is subsequently
        // opened with OPEN_REPARSE_POINT and checked. Each parent stays pinned.
        for(auto const& entry:std::filesystem::recursive_directory_iterator(utility/L"Files"))
        {
            if(Source.size()>=32768)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_OPEN_FILES));
            auto attrs=::GetFileAttributesW(entry.path().c_str());
            if(attrs==INVALID_FILE_ATTRIBUTES)winrt::throw_last_error();
            if(attrs&FILE_ATTRIBUTE_REPARSE_POINT)throw winrt::hresult_access_denied();
            Source.push_back(Pin(utility,entry.path().lexically_relative(utility),bool(attrs&FILE_ATTRIBUTE_DIRECTORY)));
        }
        auto templatePin=Pin(utility,L"SystemTemplate.vhdx",false);
        bool efi=false,kernelFile=false,systemHive=false;
        for(auto const& node:Source)
        {
            efi|=!::_wcsicmp(node.Relative.c_str(),L"Files\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
            kernelFile|=!::_wcsicmp(node.Relative.c_str(),L"Files\\Windows\\System32\\ntoskrnl.exe");
            systemHive|=!::_wcsicmp(node.Relative.c_str(),L"Files\\Windows\\System32\\config\\SYSTEM");
        }
        if(!efi||!kernelFile||!systemHive)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"The owned base layer has no complete Windows UtilityVM boot assets.");
        auto asset=HcsNamespaceIdentity::NewKernelId();
        Record={{"Version",1},{"Revision",0},{"AssetId",asset},{"KernelId",kernel},{"ManagedId",managed},
            {"OwnerSid",ownerSid},{"BaseLayerId",configuration.BaseLayerId},{"BaseWitness",store.ReadWitness(configuration.BaseLayerId)},
            {"SourceTemplate",templatePin.Identity},{"SourceFiles",Json::array()},{"TargetFiles",Json::array()}};
        for(auto const& node:Source)Record["SourceFiles"].push_back({{"Relative",winrt::to_string(node.Relative.wstring())},{"Witness",node.Identity}});
        Commit(store,"Reserved");
        // Retain the source base permanently until an explicitly proved epoch
        // teardown. Failed/unknown copy/create does not release this reference.
        catalog.Reference(configuration.BaseLayerId,asset,true,HcsLayers::Unsigned(catalog.Snapshot().at("Revision")));store.Publish(catalog);
        Commit(store,"CopyIntent");
        auto witness=store.CreateOwnedDirectory(asset);AssetPin=store.PinOwnedDirectory(witness);
        Root=store.LayerPath(asset);Boot=Root/L"Files";Scratch=Root/L"sandbox.vhdx";
        for(auto const& node:Source)
        {
            if(node.Relative==L"UtilityVM")continue;
            if(node.Directory)Directory(Root/node.Relative);else Copy(node.Pin.get(),Root/node.Relative);
            Target.push_back(Pin(Root,node.Relative,node.Directory));
        }
        Copy(templatePin.Pin.get(),Scratch);Target.push_back(Pin(Root,L"sandbox.vhdx",false,true));
        // Exact documented optional export ABI: hcsshim internal/wclayer/
        // wclayer.go: grantVmAccess(vmid string, filepath string) (hr error).
        auto module=::LoadLibraryExW(L"vmcompute.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module)winrt::throw_last_error();
        struct Free{HMODULE M;~Free(){::FreeLibrary(M);}} free{module};
        using Grant=HRESULT(WINAPI*)(PCWSTR,PCWSTR);
        auto grant=reinterpret_cast<Grant>(::GetProcAddress(module,"GrantVmAccess"));
        if(!grant)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This host does not export WCOW GrantVmAccess.");
        Commit(store,"GrantAccessIntent");
        winrt::check_hresult(grant(winrt::to_hstring(kernel).c_str(),Scratch.c_str()));
        for(auto const& node:Target)Record["TargetFiles"].push_back({{"Relative",winrt::to_string(node.Relative.wstring())},{"Witness",node.Identity}});
        Record["DirectoryWitness"]=witness;
        Verify();Commit(store,"Ready");
    }
    void Verify()const
    {for(auto const& node:Source)if(Identity(node.Pin.get(),node.Directory)!=node.Identity)throw winrt::hresult_access_denied();
     for(auto const& node:Target)if(Identity(node.Pin.get(),node.Directory)!=node.Identity)throw winrt::hresult_access_denied();}
    std::string BootPath()const{return winrt::to_string(Boot.wstring());}
    std::string ScratchPath()const{return winrt::to_string(Scratch.wstring());}
    Json const& Evidence()const{return Record;}
};
}
