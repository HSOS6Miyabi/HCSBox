// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace NanaBox::UefiScsiBoot
{
    struct Slot
    {
        std::string_view Controller;
        std::uint32_t Lun;
        bool HasBootableKindAndBacking; // Valid kind + configured path, not guest bootability evidence.
    };

    inline std::string CanonicalControllerGuid(std::string_view text)
    {
        if (text.size() == 38 && text.front() == '{' && text.back() == '}')
            text = text.substr(1, 36);
        if (text.size() != 36) return {};
        std::string value(text);
        bool nonzero = false;
        for (std::size_t i = 0; i < value.size(); ++i)
        {
            auto& ch = value[i];
            if (i == 8 || i == 13 || i == 18 || i == 23)
            {
                if (ch != '-') return {};
                continue;
            }
            if (ch >= 'A' && ch <= 'F') ch += 'a' - 'A';
            if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'f')) return {};
            nonzero |= ch != '0';
        }
        return nonzero ? value : std::string{};
    }

    inline std::string Resolve(std::string_view controller, std::uint32_t lun,
        std::vector<std::string_view> const& controllers, std::vector<Slot> const& slots)
    {
        auto key = CanonicalControllerGuid(controller);
        if (key.empty() || lun != 0)
            throw std::invalid_argument("UEFI SCSI boot requires a nonzero controller GUID and LUN 0");
        std::string devicePath;
        for (auto id : controllers)
            if (CanonicalControllerGuid(id) == key)
            {
                if (!devicePath.empty())
                    throw std::invalid_argument("UEFI SCSI boot controller is ambiguous");
                // HCS expects the literal Devices.Scsi dictionary key, not the display name or the user input alias.
                devicePath.assign(id);
            }
        if (devicePath.empty()) throw std::invalid_argument("UEFI SCSI boot controller is missing");
        bool found = false;
        for (auto const& slot : slots)
            if (slot.Lun == lun && CanonicalControllerGuid(slot.Controller) == key)
            {
                if (found || !slot.HasBootableKindAndBacking)
                    throw std::invalid_argument("UEFI SCSI boot requires one virtual disk or mounted ISO at the selected LUN");
                found = true;
            }
        if (!found) throw std::invalid_argument("UEFI SCSI boot target is not explicitly attached");
        return devicePath;
    }

    template<class Json>
    void Apply(Json& uefi, std::string const& devicePath, std::optional<bool> stopOnBootFailure)
    {
        uefi["BootThis"] = {{"DeviceType", "ScsiDrive"}, {"DevicePath", devicePath}, {"DiskNumber", 0}};
        if (stopOnBootFailure.has_value()) uefi["StopOnBootFailure"] = *stopOnBootFailure;
    }

    constexpr unsigned RequiredSchemaMinor(std::optional<bool> stopOnBootFailure, bool secureBoot) noexcept
    {
        // BootThis entry fields are HCS 2.1, StopOnBootFailure is 2.2,
        // and NanaBox emits ApplySecureBootTemplate for Secure Boot (2.3).
        return secureBoot ? 3u : stopOnBootFailure.has_value() ? 2u : 1u;
    }
}
