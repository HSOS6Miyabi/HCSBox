// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox::WcowScsi
{
// Microsoft hcsshim's ScsiControllerGuids[0], used by both WCOW UVM creation
// and host attach requests. Guest WCOW disk requests address this controller
// implicitly (Lun only). A numeric host map key is not its alias.
inline constexpr char Controller0[]="df6d0690-79e5-55b6-a5ec-c1e2f77f580a";
inline constexpr unsigned BootLun=0;
inline nlohmann::json InitialAttachments(nlohmann::json const& scsi)
{
    // This owned WCOW runtime provisions exactly one controller. Reject other
    // layouts, including dual "0"/GUID maps, instead of silently skipping disks.
    if(!scsi.is_object()||scsi.size()!=1||!scsi.contains(Controller0)||!scsi.at(Controller0).is_object())
        throw std::invalid_argument("Unsupported WCOW SCSI controller layout");
    auto const& attachments=scsi.at(Controller0).at("Attachments");
    if(!attachments.is_object()||!attachments.contains(std::to_string(BootLun)))
        throw std::invalid_argument("WCOW boot scratch attachment is absent");
    for(auto const& entry:attachments.items())
    {
        unsigned lun=0;
        for(char c:entry.key())
        {
            if(c<'0'||c>'9'||lun>63)throw std::invalid_argument("Invalid WCOW initial SCSI LUN");
            lun=lun*10+static_cast<unsigned>(c-'0');
        }
        if(lun>=64||entry.key()!=std::to_string(lun)||!entry.value().is_object())
            throw std::invalid_argument("Invalid WCOW initial SCSI attachment");
    }
    return attachments;
}
}
