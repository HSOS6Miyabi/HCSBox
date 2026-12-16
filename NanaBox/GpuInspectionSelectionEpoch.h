// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace NanaBox
{
    class GpuInspectionSelectionEpoch
    {
        std::uint64_t Value=0;
    public:
        std::uint64_t Capture() const noexcept { return Value; }
        void SelectionChanged() noexcept { ++Value; }
        bool Current(std::uint64_t captured) const noexcept { return captured==Value; }
    };
}
