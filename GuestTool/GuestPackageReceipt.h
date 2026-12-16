#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace GuestPackageReceipt
{
    inline bool Valid(std::string_view id, std::string_view action)
    {
        return (action == "Upgrade" || action == "Uninstall") && id.size() == 32 &&
            std::all_of(id.begin(), id.end(), [](char c)
            {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
    }

    inline std::string Marker(std::string_view id, std::string_view action)
    {
        return "NanaBox.GuestPackage.Receipt.1." + std::string(id) + "." + std::string(action);
    }

    template <typename Inspect>
    std::string_view Read(std::filesystem::path const& root, std::string_view id,
        std::string_view action, Inspect inspect)
    {
        if (!Valid(id, action)) return "Unknown";
        auto directory = root / ("NanaBoxMaintenance-" + std::string(id));
        if (!inspect(directory, true)) return "Unknown";
        auto read = [&](char const* leaf) -> std::string
        {
            auto path = directory / leaf;
            if (!inspect(path, false)) return {};
            std::ifstream stream(path, std::ios::binary);
            char buffer[96]{};
            stream.read(buffer, sizeof(buffer));
            if (!stream.eof() || stream.bad()) return {};
            return std::string(buffer, static_cast<std::size_t>(stream.gcount()));
        };
        if (read("owner") != "NanaBox.GuestPackage." + std::string(id) ||
            read("receipt-v1") != Marker(id, action)) return "Unknown";
        auto result = read("result.txt");
        if (result == "Success") return "Success";
        if (result == "Failed") return "Failed";
        return "Unknown";
    }
}
