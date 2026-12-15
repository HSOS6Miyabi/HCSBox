// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include "WindowsGuestToolNativePublisherTrust.h"
#include "WindowsGuestToolOwnedUpdate.h"
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::GuestToolOwnedUpdate
{
    // This key must be provided by trusted deployment or be compiled into the
    // installed worker. Nothing may deserialize it from the submitted job.
    using NativePublisherPin=PublisherTrust::Pin;
    inline StageDigest HashNativeStage(unsigned char const* bytes,std::size_t size)
    {
        StageDigest digest{};
        if(size>32u*1024u*1024u||::BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
            const_cast<PUCHAR>(bytes),static_cast<ULONG>(size),digest.data(),
            static_cast<ULONG>(digest.size()))<0)throw std::runtime_error("Cannot hash detached update content");
        return digest;
    }

    template<class Use>
    bool WithNativePublisher(NativePublisherPin const& pin,Use use)
    {
        struct Algorithm
        {
            BCRYPT_ALG_HANDLE Value=nullptr;
            ~Algorithm(){if(Value)::BCryptCloseAlgorithmProvider(Value,0);}
        } algorithm;
        struct Key
        {
            BCRYPT_KEY_HANDLE Value=nullptr;
            ~Key(){if(Value)::BCryptDestroyKey(Value);}
        } key;
        if(::BCryptOpenAlgorithmProvider(&algorithm.Value,BCRYPT_ECDSA_P256_ALGORITHM,nullptr,0)<0)return false;
        struct PublicBlob
        {
            BCRYPT_ECCKEY_BLOB Header{BCRYPT_ECDSA_PUBLIC_P256_MAGIC,32};
            NativePublisherPin Coordinates{};
        } blob;
        blob.Coordinates=pin;
        static_assert(sizeof(PublicBlob)==sizeof(BCRYPT_ECCKEY_BLOB)+64);
        if(::BCryptImportKeyPair(algorithm.Value,nullptr,BCRYPT_ECCPUBLIC_BLOB,&key.Value,
            reinterpret_cast<PUCHAR>(&blob),sizeof(blob),0)<0)return false;
        return use(key.Value);
    }

    inline bool VerifyNativePublisher(NativePublisherPin const& pin,
        StageDigest const& digest,StageSignature const& signature)
    {
        return WithNativePublisher(pin,[&](BCRYPT_KEY_HANDLE key)
        {
            return ::BCryptVerifySignature(key,nullptr,const_cast<PUCHAR>(digest.data()),
                static_cast<ULONG>(digest.size()),const_cast<PUCHAR>(signature.data()),
                static_cast<ULONG>(signature.size()),0)>=0;
        });
    }

    // Used only inside the installed-worker copy after protected rendezvous.
    // There is deliberately no registration, transport, or command-line entry.
    template<class Consume,class WaitOwner>
    void ApplyAuthenticatedNativeStage(StageOperation const& received,StageOperation const& authorized,
        std::vector<unsigned char> core,std::vector<unsigned char> uninstall,StageSignature const& signature,
        NativePublisherPin const& pin,Consume consume,WaitOwner waitOwner)
    {
        ConsumeNativeUpdateStage(received,authorized,std::move(core),std::move(uninstall),signature,
            HashNativeStage,[&](auto const& hash,auto const& sign){return VerifyNativePublisher(pin,hash,sign);},
            consume,waitOwner,[](auto const& binary,auto const& script)
        {
            if(!TryUpgradeExisting([&](PayloadSlot slot,std::wstring const& target)
            {
                auto const& bytes=slot==PayloadSlot::Core?binary:script;
                Detail::FileHandle destination;
                destination.value=CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                if(destination.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Could not stage the signed Guest Tool member");
                DWORD written{};
                if(!WriteFile(destination.value,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)||
                    written!=bytes.size()||!FlushFileBuffers(destination.value))
                    Detail::Fail(L"Could not durably stage the signed Guest Tool member");
            }))throw std::runtime_error("Native maintenance cannot install missing Guest Tool services");
        });
    }
}
#endif
