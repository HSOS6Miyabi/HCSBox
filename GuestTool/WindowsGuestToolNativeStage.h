// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace NanaBox::GuestToolOwnedUpdate
{
    using StageDigest=std::array<unsigned char,32>;
    using StageSignature=std::array<unsigned char,64>;
    using StageManifest=std::array<unsigned char,80>;

    // The publisher signs exactly this domain-separated manifest. The package
    // has two positional members; the wire cannot select paths or executables.
    // Trust roots must be provisioned independently of transport and package.
    inline StageManifest EncodeStageManifest(std::uint32_t coreSize,StageDigest const& core,
        std::uint32_t uninstallSize,StageDigest const& uninstall) noexcept
    {
        StageManifest result{};
        constexpr char marker[]="NBUPX64\x01";
        for(unsigned i=0;i<8;++i)result[i]=static_cast<unsigned char>(marker[i]);
        auto put=[&](unsigned offset,std::uint32_t size,StageDigest const& digest)
        {
            for(unsigned i=0;i<4;++i)result[offset+i]=static_cast<unsigned char>(size>>(24-8*i));
            for(unsigned i=0;i<32;++i)result[offset+4+i]=digest[i];
        };
        put(8,coreSize,core);put(44,uninstallSize,uninstall);
        return result;
    }

    struct StageOperation
    {
        StageDigest Operation{},ManifestHash{};
        std::uint64_t OwnerPid=0,OwnerCreationTime=0;
    };

    // Calls are in a fail-closed order. The platform adapter must obtain the
    // authorization and owner process from authenticated inherited handles,
    // not from command-line PID/nonce or guest writable files. Consume must
    // atomically spend the exact one-use authorization across worker processes.
    // WaitOwner must recheck process identity and must be bounded.
    // No production channel may enable this before those adapters and the
    // publisher key provisioning are present.
    template<class Hash,class VerifyPublisher,class Consume,class WaitOwner,class Apply>
    void ConsumeNativeUpdateStage(StageOperation const& received,StageOperation const& authorized,
        std::vector<unsigned char> core,std::vector<unsigned char> uninstall,
        StageSignature const& signature,Hash hash,VerifyPublisher verifyPublisher,
        Consume consume,WaitOwner waitOwner,Apply apply)
    {
        constexpr unsigned MaxCore=32u*1024u*1024u,MaxUninstaller=512u*1024u;
        StageDigest const empty{};
        if(!received.OwnerPid||!received.OwnerCreationTime||received.Operation==empty||
           received.Operation!=authorized.Operation||received.ManifestHash!=authorized.ManifestHash||
           received.OwnerPid!=authorized.OwnerPid||received.OwnerCreationTime!=authorized.OwnerCreationTime)
            throw std::runtime_error("Detached update operation identity mismatch");
        if(core.empty()||core.size()>MaxCore||uninstall.empty()||uninstall.size()>MaxUninstaller)
            throw std::runtime_error("Detached update payload bounds exceeded");
        const auto manifest=EncodeStageManifest(static_cast<std::uint32_t>(core.size()),hash(core.data(),core.size()),
            static_cast<std::uint32_t>(uninstall.size()),hash(uninstall.data(),uninstall.size()));
        const auto manifestDigest=hash(manifest.data(),manifest.size());
        if(manifestDigest!=received.ManifestHash||!verifyPublisher(manifestDigest,signature))
            throw std::runtime_error("Detached update publisher verification failed");
        if(!consume(authorized))
            throw std::runtime_error("Detached update authorization is unavailable or already consumed");
        if(!waitOwner(authorized.OwnerPid,authorized.OwnerCreationTime))
            throw std::runtime_error("The verified Guest Tool owner did not exit before the deadline");
        apply(static_cast<std::vector<unsigned char> const&>(core),
              static_cast<std::vector<unsigned char> const&>(uninstall));
    }
}
