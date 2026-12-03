// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Read-only WCOW guest helper; no driver installation or device mutations.
#include "../NanaBox/DeviceLocationIdentity.h"
#include <Mile.Json.h>
#include <set>
#include <cstdio>
static std::string Utf8(std::wstring const& s)
{int n=::WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);if(n<=0)throw std::runtime_error("UTF-8 conversion failed");std::string r(n,'\0');if(::WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),r.data(),n,nullptr,nullptr)!=n)throw std::runtime_error("UTF-8 conversion failed");return r;}
int wmain(int argc,wchar_t** argv)
{
    try
    {
        if(argc!=2)return 2;std::wstring parent=argv[1];
        if(parent.size()>256||parent.rfind(L"VMBUS\\{44c4f61d-4444-4400-9d52-802e27ede19f}\\{",0)!=0||parent.back()!=L'}')return 2;
        auto node=NanaBox::DeviceLocation::Locate(parent);DEVINST child=0;NanaBox::DeviceLocation::Check(::CM_Get_Child(&child,node,0));
        auto paths=nlohmann::json::array();std::set<std::wstring> seen;
        for(unsigned count=0;;++count)
        {
            if(count>=64)throw std::runtime_error("Too many assigned-device child nodes");
            for(auto const& path:NanaBox::DeviceLocation::Paths(child))if(seen.emplace(path).second)paths.push_back(Utf8(path));
            DEVINST sibling=0;auto status=::CM_Get_Sibling(&sibling,child,0);if(status==CR_NO_SUCH_DEVNODE)break;NanaBox::DeviceLocation::Check(status);child=sibling;
        }
        auto text=nlohmann::json{{"Version",1},{"ParentInstanceId",Utf8(parent)},{"LocationPaths",paths}}.dump();if(text.size()>32768)return 3;
        DWORD written=0;if(!::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE),text.data(),static_cast<DWORD>(text.size()),&written,nullptr)||written!=text.size())return 4;return 0;
    }
    catch(...){return 1;}
}
