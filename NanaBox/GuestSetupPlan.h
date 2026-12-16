// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace NanaBox
{
    // Only the initial read-only probe can choose media. Never fall back to
    // another transport after a write, an interrupted upload or a lost reply.
    enum class GuestSetupAction { Mount, Upgrade, Pending };

    struct GuestSetupPlan
    {
        GuestSetupAction Action;
        std::string Platform;
        bool Installed = false;
    };

    inline constexpr bool GuestSetupMediaOnly(std::string_view platform) noexcept
    {
        return platform == "windows-arm64";
    }
    inline constexpr int GuestPlatformIndex(std::string_view platform)
    {
        if (platform == "linux-amd64") return 0;
        if (platform == "linux-arm64") return 1;
        if (platform == "windows-x64") return 2;
        if (GuestSetupMediaOnly(platform)) return 3;
        return -1;
    }

    // Older Windows agents enforce a seven-file allowlist plus manifest.
    // Never send a GUI/bootstrap archive to a VSOCK maintenance endpoint.
    inline std::string GuestPackageAsset(std::string const& platform, bool installerMedia,
        nlohmann::json const& assets)
    {
        if (platform == "linux-amd64") return "nanabox-linux-guest-amd64.tar.gz";
        if (platform == "linux-arm64") return "nanabox-linux-guest-arm64.tar.gz";
        if (GuestSetupMediaOnly(platform))
        {
            if (!installerMedia)
                throw std::invalid_argument("Windows ARM64 is supported only with the installer DVD.");
            for (auto const& asset : assets)
                if (asset.at("name") == "WindowsGuestSetup-arm64.zip")
                    return "WindowsGuestSetup-arm64.zip";
            throw std::invalid_argument("This release has no Windows ARM64 installer DVD package.");
        }
        if (platform != "windows-x64") throw std::invalid_argument("Unsupported guest platform");
        if (installerMedia)
            for (auto const& asset : assets)
                if (asset.at("name") == "WindowsGuestSetup-x64.zip")
                    return "WindowsGuestSetup-x64.zip";
        return "WindowsGuestTool-x64.zip";
    }

    inline GuestSetupPlan PlanGuestSetup(std::string const& fallback, nlohmann::json const* probe)
    {
        // A null probe specifically means the guest listener refused a
        // connection. An ambiguous timeout or invalid reply is not absence.
        if (!probe)
        {
            if (GuestPlatformIndex(fallback) < 0)
                throw std::invalid_argument("Select a supported guest platform for the installer DVD.");
            return {GuestSetupAction::Mount, fallback};
        }

        auto platform = probe->at("Platform").get<std::string>();
        if (GuestPlatformIndex(platform) < 0 || GuestSetupMediaOnly(platform))
            throw std::invalid_argument("No Guest Tool release package for the detected platform.");
        bool installed = probe->at("Installed").get<bool>();
        bool capable = probe->at("CanManage").get<bool>();
        auto reason = probe->value("CannotManageReason", std::string());
        if (auto upload = probe->find("MaintenanceUploadActive"); upload != probe->end())
        {
            if (!upload->is_boolean() || (upload->get<bool>() && (!installed || capable || reason != "Busy")))
                throw std::invalid_argument("Inconsistent Guest Tool upload status.");
        }
        if (capable && (!installed || !reason.empty()))
            throw std::invalid_argument("Inconsistent Guest Tool capability response.");
        auto result = probe->value("LastResult", std::string());
        if (result == "Pending" || reason == "Busy")
            return {GuestSetupAction::Pending, platform, installed};
        if (!result.empty() && result != "Success" && result != "Failed")
            throw std::invalid_argument("Unknown Guest Tool maintenance state.");

        return {capable ? GuestSetupAction::Upgrade : GuestSetupAction::Mount, platform, installed};
    }
}
