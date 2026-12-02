// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciLiveWire.h"
#include "RuntimeControl.h"
#include <functional>
namespace NanaBox
{
    inline std::function<nlohmann::json(nlohmann::json const&)> CreateVirtualPciLiveClient(std::wstring path)
    {
        if(path.empty())throw winrt::hresult_invalid_argument(L"Save and start an owned VM before live PCI work.");
        return [path=std::move(path)](nlohmann::json const& request)
        {
            VirtualPciLive::Validate(request);
            auto status=RequestRuntimeControl(path,{{"Version",1},{"Command","Status"}});
            return RequestRuntimeControl(path,{{"Version",1},{"Command","VirtualPci"},
                {"ExpectedInstance",RuntimeInstanceFromStatus(status)},{"Request",request}},90000);
        };
    }
}
