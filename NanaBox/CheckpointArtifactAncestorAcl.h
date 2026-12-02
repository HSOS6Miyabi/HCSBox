// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <winrt/base.h>

namespace NanaBox::CheckpointArtifacts
{
    inline void RequireAncestorAclSafe(PACL acl,bool creatingLeaf,bool directParent,PSID installer)
    {
        if(!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied();
        const DWORD mutation=DELETE|WRITE_DAC|WRITE_OWNER|FILE_DELETE_CHILD|FILE_WRITE_ATTRIBUTES|FILE_WRITE_EA|
            ((creatingLeaf&&directParent)?(FILE_ADD_FILE|FILE_ADD_SUBDIRECTORY):0);
        for(DWORD index=0;index<acl->AceCount;++index)
        {
            void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
            if(header->AceFlags&INHERIT_ONLY_ACE)continue;if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
            auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=allowed->Mask;
            GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};::MapGenericMask(&mask,&mapping);
            auto sid=&allowed->SidStart;
            if((mask&mutation)&&!(sid&&(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid)))&&!(installer&&::EqualSid(sid,installer)))
                throw winrt::hresult_access_denied(L"Checkpoint artifact ancestor permits untrusted replacement.");
        }
    }
}
