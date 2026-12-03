// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>

namespace NanaBox::HcsLayers
{
    // std::filesystem treats \\?\ as the root and C: (or UNC) as a
    // relative component. That namespace root is not a filesystem ancestor.
    // Preserve extended path spelling and stop pins at the actual volume/share.
    inline std::wstring VmStorageFilesystemRoot(std::wstring const& path)
    {
        auto starts=[&](std::wstring_view prefix)
        {
            if(path.size()<prefix.size())return false;
            for(std::size_t i=0;i<prefix.size();++i)
            {
                auto a=path[i],b=prefix[i];
                if(a>=L'a'&&a<=L'z')a-=L'a'-L'A';
                if(b>=L'a'&&b<=L'z')b-=L'a'-L'A';
                if(a!=b)return false;
            }
            return true;
        };
        auto drive=[&](std::size_t offset)
        {
            return path.size()>=offset+3&&((path[offset]>=L'A'&&path[offset]<=L'Z')||
                (path[offset]>=L'a'&&path[offset]<=L'z'))&&path[offset+1]==L':'&&path[offset+2]==L'\\';
        };
        auto share=[&](std::size_t begin)->std::wstring
        {
            auto server=path.find(L'\\',begin);
            if(server==path.npos||server==begin)throw std::invalid_argument("A filesystem share root is required");
            auto end=path.find(L'\\',server+1);
            if(server+1==path.size()||end==server+1)throw std::invalid_argument("A filesystem share root is required");
            return path.substr(0,end==path.npos?path.size():end+1);
        };
        if(drive(0))return path.substr(0,3);
        if(starts(L"\\\\?\\")||starts(L"\\\\.\\"))
        {
            if(drive(4))return path.substr(0,7);
            if(starts(L"\\\\?\\UNC\\"))return share(8);
            if(starts(L"\\\\?\\Volume{"))
            {
                auto end=path.find(L"}\\",11);
                // A volume root contains an exact GUID, not an arbitrary device name.
                bool valid=end==47;
                for(std::size_t i=11;valid&&i<47;++i)
                {
                    auto ch=path[i];
                    bool separator=i==19||i==24||i==29||i==34;
                    valid=separator?ch==L'-':((ch>=L'0'&&ch<=L'9')||
                        (ch>=L'a'&&ch<=L'f')||(ch>=L'A'&&ch<=L'F'));
                }
                if(valid)return path.substr(0,end+2);
            }
            constexpr std::wstring_view device=L"\\\\?\\GLOBALROOT\\Device\\";
            if(starts(device))
            {
                auto end=path.find(L'\\',device.size());
                if(end!=path.npos&&end>device.size())return path.substr(0,end+1);
            }
            throw std::invalid_argument("The device namespace is not a filesystem ancestor");
        }
        if(starts(L"\\\\"))return share(2);
        throw std::invalid_argument("An absolute filesystem path is required");
    }
    inline std::wstring VmStorageFilesystemParent(std::wstring const& path,std::wstring const& root)
    {
        if(path.size()<=root.size())return root;
        auto length=path.size();
        while(length>root.size()&&path[length-1]==L'\\')--length;
        if(length<=root.size())return root;
        auto end=path.find_last_of(L'\\',length-1);
        return end==path.npos||end<root.size()?root:path.substr(0,end);
    }
}
