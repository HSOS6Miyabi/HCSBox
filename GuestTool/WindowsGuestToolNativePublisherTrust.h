// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeStage.h"
#include <algorithm>
#include <optional>

namespace NanaBox::GuestToolOwnedUpdate::PublisherTrust
{
    using Pin=std::array<unsigned char,64>; // ECDSA P-256 x||y, big endian.
    // Product domain, schema V1, stable lane, x64, five reserved zero bytes.
    inline constexpr std::array<unsigned char,16> Marker{
        'N','B','G','T','R','U','S','T',1,1,0x64,0,0,0,0,0};
    using Record=std::array<unsigned char,112>;
    struct Config { Pin Key; StageDigest Fingerprint; };

    // Only call on bytes sourced from independent protected provisioning.
    // The fingerprint is SHA-256 of the 64 coordinate bytes, not of DER/SPKI.
    template<class Hash,class ValidateKey>
    std::optional<Config> Decode(unsigned char const* data,std::size_t size,Hash hash,ValidateKey valid)
    {
        if(!data||size!=Record{}.size()||!std::equal(Marker.begin(),Marker.end(),data))return {};
        Config config{};
        std::copy_n(data+Marker.size(),config.Key.size(),config.Key.begin());
        std::copy_n(data+Marker.size()+config.Key.size(),config.Fingerprint.size(),config.Fingerprint.begin());
        if(config.Key==Pin{}||config.Fingerprint!=hash(config.Key.data(),config.Key.size())||
           !valid(config.Key))return {};
        return config;
    }
}
