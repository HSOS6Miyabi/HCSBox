// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcPeer.h"
#include <sddl.h>
#include <string_view>
#include <cstddef>

namespace NanaBox::GuestFilesystemRpc
{
    // A writable attachment does not imply safe opened-object deletion.
    // FILE_ALL_ACCESS (0x1f01ff) without DELETE (0x10000) or
    // FILE_DELETE_CHILD (0x40) still permits data writes and append.
    inline char const* VolumeFileAccess(bool ReadOnly,bool ObjectDelete)
    {return ReadOnly?"0x1200a9":ObjectDelete?"FA":"0x1e01bf";}

    inline std::string VolumeFileSecurity(HANDLE Token,bool ReadOnly,bool Confined,bool ObjectDelete=false)
    {
        if(Confined)Caller::ValidateDecoderClientToken(Token);
        auto information=[&](TOKEN_INFORMATION_CLASS kind)
        {
            DWORD bytes=0;::GetTokenInformation(Token,kind,nullptr,0,&bytes);
            if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||bytes<sizeof(DWORD)||bytes>65536)
                throw Error("Cannot inspect volume security token",ERROR_ACCESS_DENIED);
            std::vector<BYTE> result(bytes);
            if(!::GetTokenInformation(Token,kind,result.data(),bytes,&bytes))throw Error("Cannot inspect volume security token",::GetLastError());
            return result;
        };
        auto text=[](PSID sid)
        {
            LPWSTR value=nullptr;
            if(!::ConvertSidToStringSidW(sid,&value))throw Error("Cannot encode volume security identity",::GetLastError());
            struct Local {LPWSTR Value;~Local(){::LocalFree(Value);}} owner{value};
            std::string result;
            for(auto c:std::wstring_view(value)){if(c>127)throw Error("Invalid volume security identity",ERROR_INVALID_SID);result.push_back(static_cast<char>(c));}
            return result;
        };
        auto user=information(TokenUser);
        if(user.size()<sizeof(TOKEN_USER))throw Error("Invalid volume security token",ERROR_ACCESS_DENIED);
        auto access=VolumeFileAccess(ReadOnly,ObjectDelete);
        // AccessCheck requires both owner and primary group even when the
        // self-relative descriptor otherwise passes IsValidSecurityDescriptor.
        // SYSTEM ownership avoids granting the accessing user implicit owner
        // rights; access continues to be governed by the existing exact DACL.
        auto result=std::string("O:SYG:SYD:P(A;;")+(ReadOnly?"FA":access)+";;;SY)(A;;"+access+";;;"+text(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid)+")";
        if(Confined)
        {
            // The volume descriptor must satisfy both token checks. A User-only
            // ACL would deny this decoder's restricting SID pass; broad BU/WD
            // access would admit unrelated decoder restrictions instead.
            auto restricted=information(TokenRestrictedSids);
            auto groups=reinterpret_cast<TOKEN_GROUPS const*>(restricted.data());
            if(restricted.size()<offsetof(TOKEN_GROUPS,Groups)+4*sizeof(SID_AND_ATTRIBUTES)||groups->GroupCount!=4)
                throw Error("A unique decoder restriction is required for the volume",ERROR_ACCESS_DENIED);
            PSID capability=nullptr;
            for(DWORD i=0;i<groups->GroupCount;++i)
            {
                auto sid=groups->Groups[i].Sid;
                if(!::IsWellKnownSid(sid,WinBuiltinUsersSid)&&!::IsWellKnownSid(sid,WinWorldSid)&&!IsWinFspStartupRestriction(sid))
                {if(capability)throw Error("Ambiguous decoder volume restriction",ERROR_ACCESS_DENIED);capability=sid;}
            }
            if(!capability)throw Error("Missing decoder volume restriction",ERROR_ACCESS_DENIED);
            result+="(A;;"+std::string(access)+";;;"+text(capability)+")";
        }
        return result;
    }
}
