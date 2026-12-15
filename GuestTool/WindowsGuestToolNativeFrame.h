// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeStage.h"
#include <cstddef>

namespace NanaBox::GuestToolOwnedUpdate
{
    inline constexpr std::size_t NativeStageOverhead=80+64;
    inline constexpr std::size_t NativeStageMaxCore=32u*1024u*1024u;
    inline constexpr std::size_t NativeStageMaxUninstaller=512u*1024u;

    struct NativeStageMembers
    {
        StageManifest Manifest{};
        StageSignature Signature{};
        std::vector<unsigned char> Core,Uninstaller;
    };

    // Parse only the exact signed frame exported by the offline signer.
    // No ZIP extraction, paths, executable selectors, or ignored trailing data.
    inline NativeStageMembers DecodeNativeStagePackage(unsigned char const* frame,std::size_t size)
    {
        if(!frame||size<NativeStageOverhead||
            size>NativeStageOverhead+NativeStageMaxCore+NativeStageMaxUninstaller)
            throw std::runtime_error("Invalid signed native update size");
        constexpr char marker[]="NBUPX64\x01";
        for(unsigned i=0;i<8;++i)
            if(frame[i]!=static_cast<unsigned char>(marker[i]))
                throw std::runtime_error("Invalid signed native update domain");
        auto length=[&](unsigned offset)
        {
            std::size_t result=0;
            for(unsigned i=0;i<4;++i)result=(result<<8)|frame[offset+i];
            return result;
        };
        const auto core=length(8),uninstaller=length(44);
        if(!core||!uninstaller||core>NativeStageMaxCore||uninstaller>NativeStageMaxUninstaller||
            core+uninstaller!=size-NativeStageOverhead)
            throw std::runtime_error("Invalid signed native update member lengths");
        NativeStageMembers result;
        for(unsigned i=0;i<80;++i)result.Manifest[i]=frame[i];
        for(unsigned i=0;i<64;++i)result.Signature[i]=frame[80+i];
        result.Core.assign(frame+NativeStageOverhead,frame+NativeStageOverhead+core);
        result.Uninstaller.assign(frame+NativeStageOverhead+core,frame+size);
        return result;
    }

    // Numeric handle arguments carry no authority themselves. The worker
    // must establish LocalSystem context and validate its inherited capability
    // handles and the identity of the actual owner process.
    inline std::uintptr_t ParseDetachedHandle(wchar_t const* text)
    {
        std::uintptr_t result=0;
        if(!text||!*text||*text==L'0')throw std::runtime_error("Invalid detached capability handle");
        for(;*text;++text)
        {
            if(*text<L'0'||*text>L'9'||result>(UINTPTR_MAX-static_cast<unsigned>(*text-L'0'))/10)
                throw std::runtime_error("Invalid detached capability handle");
            result=result*10+static_cast<unsigned>(*text-L'0');
        }
        if(result==UINTPTR_MAX)throw std::runtime_error("Invalid detached capability handle");
        return result;
    }
}
