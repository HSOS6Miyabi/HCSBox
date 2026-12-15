// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativePublisherTrust.h"
#include <openssl/ec.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>
#include <cassert>
#include <memory>
namespace Native=NanaBox::GuestToolOwnedUpdate;
namespace Trust=Native::PublisherTrust;

Native::StageDigest Hash(unsigned char const* data,std::size_t size)
{
    Native::StageDigest digest{};
    assert(SHA256(data,size,digest.data()));return digest;
}
int main()
{
    std::unique_ptr<EC_GROUP,decltype(&EC_GROUP_free)> group{EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1),EC_GROUP_free};
    assert(group);
    std::array<unsigned char,65> compressed{};
    assert(EC_POINT_point2oct(group.get(),EC_GROUP_get0_generator(group.get()),POINT_CONVERSION_UNCOMPRESSED,
        compressed.data(),compressed.size(),nullptr)==compressed.size());
    auto valid=[&](Trust::Pin const& key)
    {
        std::array<unsigned char,65> serialized{4};
        std::copy(key.begin(),key.end(),serialized.begin()+1);
        std::unique_ptr<EC_POINT,decltype(&EC_POINT_free)> point{EC_POINT_new(group.get()),EC_POINT_free};
        return point&&EC_POINT_oct2point(group.get(),point.get(),serialized.data(),serialized.size(),nullptr)==1&&
            EC_POINT_is_on_curve(group.get(),point.get(),nullptr)==1;
    };
    Trust::Record bytes{};
    std::copy(Trust::Marker.begin(),Trust::Marker.end(),bytes.begin());
    std::copy(compressed.begin()+1,compressed.end(),bytes.begin()+16);
    auto fingerprint=[&] {const auto digest=Hash(bytes.data()+16,64);std::copy(digest.begin(),digest.end(),bytes.begin()+80);};
    auto parse=[&] {return Trust::Decode(bytes.data(),bytes.size(),Hash,valid);};
    fingerprint();const auto expected=bytes;
    const auto config=parse();assert(config&&config->Fingerprint==Hash(bytes.data()+16,64));
    assert(!Trust::Decode(nullptr,bytes.size(),Hash,valid));
    for(std::size_t i=0;i<bytes.size();++i)
    {
        assert(!Trust::Decode(bytes.data(),i,Hash,valid));
        bytes[i]^=1;assert(!parse());bytes=expected;
    }
    std::vector<unsigned char> extra(bytes.begin(),bytes.end());extra.push_back(0);
    assert(!Trust::Decode(extra.data(),extra.size(),Hash,valid));
    std::fill_n(bytes.begin()+16,64,0);fingerprint();assert(!parse());
    std::fill_n(bytes.begin()+16,64,255);fingerprint();assert(!parse()); // invalid point, matching checksum
}
