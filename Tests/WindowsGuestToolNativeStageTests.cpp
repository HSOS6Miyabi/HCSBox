// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeStage.h"
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <cassert>
#include <memory>

using namespace NanaBox::GuestToolOwnedUpdate;
static StageDigest Digest(unsigned char const* bytes,std::size_t size)
{
    StageDigest value{};
    assert(SHA256(bytes,size,value.data()));
    return value;
}
int main()
{
    const std::vector<unsigned char> core{1,2,3},uninstaller{4,5};
    auto manifest=EncodeStageManifest(3,Digest(core.data(),core.size()),2,Digest(uninstaller.data(),uninstaller.size()));
    assert(manifest[0]=='N'&&manifest[7]==1&&manifest[11]==3&&manifest[47]==2);
    StageOperation approved{};
    approved.Operation[0]=9;
    approved.ManifestHash=Digest(manifest.data(),manifest.size());
    approved.OwnerPid=14;approved.OwnerCreationTime=27;
    using Key=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
    Key key(EVP_PKEY_Q_keygen(nullptr,nullptr,"EC","prime256v1"),EVP_PKEY_free);
    assert(key);
    using Context=std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)>;
    Context signer(EVP_PKEY_CTX_new(key.get(),nullptr),EVP_PKEY_CTX_free);
    assert(EVP_PKEY_sign_init(signer.get())>0);
    assert(EVP_PKEY_CTX_set_signature_md(signer.get(),EVP_sha256())>0);
    std::vector<unsigned char> der(128);
    auto length=der.size();
    assert(EVP_PKEY_sign(signer.get(),der.data(),&length,approved.ManifestHash.data(),32)>0);
    auto const* raw=der.data();
    using Signature=std::unique_ptr<ECDSA_SIG,decltype(&ECDSA_SIG_free)>;
    Signature signature(d2i_ECDSA_SIG(nullptr,&raw,length),ECDSA_SIG_free);
    StageSignature wire{};
    assert(signature&&BN_bn2binpad(ECDSA_SIG_get0_r(signature.get()),wire.data(),32)==32&&
        BN_bn2binpad(ECDSA_SIG_get0_s(signature.get()),wire.data()+32,32)==32);
    auto verify=[&](StageDigest const& hash,StageSignature const& submitted)
    {
        Signature decoded(ECDSA_SIG_new(),ECDSA_SIG_free);
        assert(ECDSA_SIG_set0(decoded.get(),BN_bin2bn(submitted.data(),32,nullptr),
            BN_bin2bn(submitted.data()+32,32,nullptr)));
        std::vector<unsigned char> encoded(128);auto* out=encoded.data();
        auto n=i2d_ECDSA_SIG(decoded.get(),&out);
        Context verifier(EVP_PKEY_CTX_new(key.get(),nullptr),EVP_PKEY_CTX_free);
        assert(EVP_PKEY_verify_init(verifier.get())>0);
        assert(EVP_PKEY_CTX_set_signature_md(verifier.get(),EVP_sha256())>0);
        return n>0&&EVP_PKEY_verify(verifier.get(),encoded.data(),n,hash.data(),hash.size())==1;
    };
    for(unsigned scenario=0;scenario<8;++scenario)
    {
        auto job=approved;
        auto bytes=core;
        auto signedBytes=wire;
        if(scenario==1)++job.OwnerCreationTime;
        if(scenario==2)++job.Operation[0];
        if(scenario==3)++bytes[0];
        if(scenario==4)++signedBytes[0];
        if(scenario==7)bytes.clear();
        bool claimed=false,waited=false,applied=false,failed=false;
        try
        {
            ConsumeNativeUpdateStage(job,approved,bytes,uninstaller,signedBytes,Digest,verify,
                [&](auto const&){claimed=true;return scenario!=5;},
                [&](auto pid,auto birth){assert(claimed&&pid==14&&birth==27);waited=true;return scenario!=6;},
                [&](auto const& a,auto const& b){assert(waited&&a==core&&b==uninstaller);applied=true;});
        }
        catch(std::runtime_error const&){failed=true;}
        assert(failed==(scenario!=0));
        assert(claimed==(scenario==0||scenario==5||scenario==6));
        assert(waited==(scenario==0||scenario==6));
        assert(applied==(scenario==0));
    }
}
