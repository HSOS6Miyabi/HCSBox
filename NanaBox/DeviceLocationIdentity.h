// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <string>
#include <vector>
#include <stdexcept>
#pragma comment(lib,"cfgmgr32.lib")
namespace NanaBox::DeviceLocation
{
// DEVPKEY_Device_LocationPaths from the Windows SDK; avoid INITGUID macro side effects.
inline constexpr DEVPROPKEY LocationPathsKey{{0xa45c254e,0xdf1c,0x4efd,{0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0}},37};
inline void Check(CONFIGRET result){if(result!=CR_SUCCESS)throw std::runtime_error("Configuration Manager device identity query failed");}
inline std::vector<std::wstring> Paths(DEVINST node)
{
    DEVPROPTYPE type=0;ULONG size=0;
    auto status=::CM_Get_DevNode_PropertyW(node,&LocationPathsKey,&type,nullptr,&size,0);
    if(status!=CR_BUFFER_SMALL||type!=DEVPROP_TYPE_STRING_LIST||size<2*sizeof(wchar_t)||size>32768*sizeof(wchar_t)||size%sizeof(wchar_t))throw std::runtime_error("Invalid device location-path property");
    std::vector<wchar_t> buffer(size/sizeof(wchar_t));Check(::CM_Get_DevNode_PropertyW(node,&LocationPathsKey,&type,reinterpret_cast<PBYTE>(buffer.data()),&size,0));
    if(type!=DEVPROP_TYPE_STRING_LIST||size>buffer.size()*sizeof(wchar_t)||size<2*sizeof(wchar_t)||size%sizeof(wchar_t))throw std::runtime_error("Device property changed during query");
    buffer.resize(size/sizeof(wchar_t));if(buffer.back()!=0||buffer[buffer.size()-2]!=0)throw std::runtime_error("Unterminated device location paths");
    std::vector<std::wstring> out;size_t start=0;
    while(start+1<buffer.size()&&buffer[start]){size_t end=start;while(end<buffer.size()&&buffer[end])++end;if(end==buffer.size()||end-start>4096||out.size()>=64)throw std::runtime_error("Device location-path bounds exceeded");out.emplace_back(buffer.data()+start,end-start);start=end+1;}
    if(out.empty())throw std::runtime_error("Device has no location path");return out;
}
inline DEVINST Locate(std::wstring instance,bool phantom=false)
{DEVINST node=0;Check(::CM_Locate_DevNodeW(&node,instance.data(),phantom?CM_LOCATE_DEVNODE_PHANTOM:CM_LOCATE_DEVNODE_NORMAL));return node;}
}
