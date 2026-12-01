// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestNetworkInventory.h"

#include <cstring>
#include <iostream>

#ifdef _WIN32
#include <winsock2.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#endif

using namespace NanaBox::GuestNetworkInventory;

namespace
{
int failures = 0;
int checks = 0;

void Check(bool condition, char const* name)
{
    ++checks;
    if (!condition)
    {
        ++failures;
        std::cerr << "FAIL " << name << '\n';
    }
}
}

int main()
{
#ifdef _WIN32
    WSADATA winsock{};
    Check(WSAStartup(MAKEWORD(2, 2), &winsock) == 0, "winsock startup");
#endif

    unsigned char mac[6] = {0x00, 0x1a, 0x2b, 0x80, 0xfe, 0xff};
    Check(Mac(mac, 6) == "00-1A-2B-80-FE-FF", "MAC formatting");
    Check(Mac(mac, 5).empty() && Mac(mac, 7).empty(), "MAC length guard");

    unsigned char mask0[4] = {0, 0, 0, 0};
    unsigned char mask24[4] = {255, 255, 255, 0};
    unsigned char mask32[4] = {255, 255, 255, 255};
    unsigned char maskBad[4] = {255, 255, 127, 0};
    Check(Prefix(mask0, 4) == 0 && Prefix(mask24, 4) == 24 && Prefix(mask32, 4) == 32,
        "IPv4 contiguous masks");
    Check(Prefix(maskBad, 4) == -1, "non-contiguous mask");

    unsigned char mask6[16];
    std::memset(mask6, 0xff, sizeof(mask6));
    Check(Prefix(mask6, 16) == 128, "IPv6 full mask");

    sockaddr_in v4{};
    v4.sin_family = AF_INET;
    unsigned char ip4[4] = {192, 168, 1, 7};
    std::memcpy(&v4.sin_addr, ip4, sizeof(ip4));
    auto address4 = Address(reinterpret_cast<sockaddr const*>(&v4), 24);
    Check(address4.is_object() && address4.value("Family", std::string{}) == "IPv4" &&
        address4.value("Address", std::string{}) == "192.168.1.7" &&
        address4.value("PrefixLength", Json{}) == Json(24), "IPv4 address shape");
    auto invalid4 = Address(reinterpret_cast<sockaddr const*>(&v4), 33);
    Check(invalid4.is_object() && invalid4["PrefixLength"].is_null(), "IPv4 prefix overflow");

    sockaddr_in6 v6{};
    v6.sin6_family = AF_INET6;
    v6.sin6_scope_id = 7;
    unsigned char ip6[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    std::memcpy(&v6.sin6_addr, ip6, sizeof(ip6));
    auto address6 = Address(reinterpret_cast<sockaddr const*>(&v6), 64);
    Check(address6.is_object() && address6.value("Family", std::string{}) == "IPv6" &&
        address6.value("Address", std::string{}) == "fe80::1" &&
        address6.value("PrefixLength", Json{}) == Json(64) &&
        address6.value("ScopeId", 0u) == 7u, "IPv6 scope and address shape");
    auto invalid6 = Address(reinterpret_cast<sockaddr const*>(&v6), 129);
    Check(invalid6.is_object() && invalid6["PrefixLength"].is_null(), "IPv6 prefix overflow");

    sockaddr unsupported{};
    unsupported.sa_family = 0;
    Check(Address(&unsupported, 0).is_null() && Address(nullptr, 0).is_null(),
        "unsupported and null addresses");

    auto inventory = Query();
    Check(inventory.is_object() && inventory["Available"].is_boolean() &&
        inventory["Complete"].is_boolean() && inventory["Interfaces"].is_array(),
        "query object shape");
    if (inventory.is_object() && inventory.value("Available", false) && inventory["Interfaces"].is_array())
    {
        Check(inventory["Interfaces"].size() <= 128, "interface cap");
        unsigned totalAddresses = 0;
        for (auto const& item : inventory["Interfaces"])
        {
            Check(item.is_object() && item["Addresses"].is_array() && item["Addresses"].size() <= 32,
                "per-interface address cap");
            if (item.is_object() && item["Addresses"].is_array())
                totalAddresses += static_cast<unsigned>(item["Addresses"].size());
        }
        Check(totalAddresses <= 512, "total address cap");
    }

#ifdef _WIN32
    WSACleanup();
#endif
    std::cout << "GuestNetworkInventory checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
