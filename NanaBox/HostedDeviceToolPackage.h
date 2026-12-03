// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"
#include <bcrypt.h>
#include <array>
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::HostedDeviceToolShare
{
using Json=nlohmann::json;
inline constexpr char ProductPackageId[]="NanaBox.HostedDeviceProbe.v1";
inline constexpr char Executable[]="HostedDeviceProbe.exe";
inline void Require(bool value){if(!value)throw winrt::hresult_access_denied();}
inline bool Digest(std::string const& s)
{if(s.size()!=64)return false;for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;return true;}
// A product package, never an executable path supplied in an API request.
// Installer deploys these exact files under Program Files with SY/BA ACLs.
class InstalledPackage
{
    std::vector<winrt::handle> Directories;
    winrt::handle Manifest,Image;
    std::filesystem::path Root;
    Json Expected;
    static winrt::handle Pin(std::filesystem::path const& path)
    {
        RuntimeStorage::CheckNoReparse(path);auto policy=RuntimeStorage::RequireProtectedStorage(path);
        winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        Require(CheckpointArtifacts::Inspect(file.get()).Identity==CheckpointArtifacts::Inspect(policy.get()).Identity);return file;
    }
    static std::string Hash(HANDLE file)
    {
        LARGE_INTEGER start{};winrt::check_bool(::SetFilePointerEx(file,start,nullptr,FILE_BEGIN));
        BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
        struct Close{BCRYPT_ALG_HANDLE& A;BCRYPT_HASH_HANDLE& H;~Close(){if(H)::BCryptDestroyHash(H);if(A)::BCryptCloseAlgorithmProvider(A,0);}} close{algorithm,hash};
        winrt::check_hresult(HRESULT_FROM_NT(::BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)));
        winrt::check_hresult(HRESULT_FROM_NT(::BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)));
        std::array<UCHAR,65536> block{};std::uint64_t total=0;
        for(;;){DWORD count=0;winrt::check_bool(::ReadFile(file,block.data(),static_cast<DWORD>(block.size()),&count,nullptr));if(!count)break;
            total+=count;if(total>64*1024*1024)throw winrt::hresult_invalid_argument();
            winrt::check_hresult(HRESULT_FROM_NT(::BCryptHashData(hash,block.data(),count,0)));}
        Require(total>0);UCHAR digest[32]{};winrt::check_hresult(HRESULT_FROM_NT(::BCryptFinishHash(hash,digest,sizeof(digest),0)));
        std::string result;for(auto c:digest){result+="0123456789abcdef"[c>>4];result+="0123456789abcdef"[c&15];}return result;
    }
public:
    InstalledPackage()
    {
#if defined(_M_ARM64)
        constexpr char Architecture[]="ARM64";
#elif defined(_M_X64)
        constexpr char Architecture[]="x64";
#else
#error Hosted device probe requires x64 or ARM64
#endif
        PWSTR raw=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramFiles,KF_FLAG_DEFAULT,nullptr,&raw));
        struct Free{PWSTR P;~Free(){::CoTaskMemFree(P);}} free{raw};
        Root=std::filesystem::path(raw)/L"NanaBox"/L"Tools"/L"HostedDeviceProbe"/std::wstring(winrt::to_hstring(Architecture));
        Directories=CheckpointArtifacts::PinAncestors(Root);Directories.push_back(RuntimeStorage::RequireProtectedStorage(Root));
        Manifest=Pin(Root/L"package.json");Image=Pin(Root/L"HostedDeviceProbe.exe");
        auto manifest=Json::parse(RuntimeStorage::ReadProtectedText(Root/L"package.json",16384));
        Require(manifest.is_object()&&manifest.size()==5&&manifest.at("Version")==1&&manifest.at("PackageId")==ProductPackageId&&
            manifest.at("Architecture")==Architecture&&manifest.at("Executable")==Executable&&Digest(manifest.at("Sha256")));
        Expected={{"Manifest",manifest},{"Root",winrt::to_string(Root.wstring())},
            {"ManifestIdentity",CheckpointArtifacts::Inspect(Manifest.get()).Identity},{"ImageIdentity",CheckpointArtifacts::Inspect(Image.get()).Identity}};
        Check();
    }
    std::string HostDirectory()const{return winrt::to_string(Root.wstring());}
    std::string HostExecutable()const{return winrt::to_string((Root/L"HostedDeviceProbe.exe").wstring());}
    Json const& Proof()const{return Expected;}
    void Check()
    {
        auto directory=RuntimeStorage::RequireProtectedStorage(Root);
        auto metadata=RuntimeStorage::RequireProtectedStorage(Root/L"package.json");
        auto image=RuntimeStorage::RequireProtectedStorage(Root/L"HostedDeviceProbe.exe");
        Require(CheckpointArtifacts::Inspect(Manifest.get()).Identity==Expected.at("ManifestIdentity").get<std::string>()&&
            CheckpointArtifacts::Inspect(Image.get()).Identity==Expected.at("ImageIdentity").get<std::string>()&&
            Json::parse(RuntimeStorage::ReadProtectedText(Root/L"package.json",16384))==Expected.at("Manifest")&&
            Hash(Image.get())==Expected.at("Manifest").at("Sha256").get<std::string>());
    }
};
}
