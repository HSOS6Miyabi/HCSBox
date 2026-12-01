// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::GuestFilesystemNamespace
{
enum class VolumeListMatch { Absent, Present, Malformed };

// FspFsctlGetVolumeList returns a bounded sequence of NUL-terminated NT
// volume names. Validate the entire reply, even after finding the share.
template<class Equal>
VolumeListMatch FindPublishedShare(std::wstring_view list,std::wstring_view remote,Equal&& equal)
{
    if(remote.size()<3||remote[0]!=L'\\'||remote[1]!=L'\\')return VolumeListMatch::Malformed;
    bool found=false;
    while(!list.empty())
    {
        auto end=list.find(L'\0');
        if(end==list.npos)return VolumeListMatch::Malformed;
        if(!end)return VolumeListMatch::Malformed;
        auto volume=list.substr(0,end);
        // NT volume name: \Device\Volume{GUID}\server\share.
        auto prefix=volume.find(L'\\',1);
        if(prefix!=volume.npos)prefix=volume.find(L'\\',prefix+1);
        if(prefix!=volume.npos&&equal(volume.substr(prefix),remote.substr(1)))found=true;
        list.remove_prefix(end+1);
    }
    return found?VolumeListMatch::Present:VolumeListMatch::Absent;
}
}
