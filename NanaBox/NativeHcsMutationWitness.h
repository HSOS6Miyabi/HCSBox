// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <utility>

namespace NanaBox
{
    // Preflight belongs outside this helper. A failed pre-submit witness
    // cannot reach HCS, and only accepted terminal success records a result.
    // This says nothing about a later attachment query or guest cut.
    template <class Before, class Submit, class Wait, class OnSuccess>
    void RunObservedNativeHcsMutation(Before&& before, Submit&& submit, Wait&& wait, OnSuccess&& success)
    {
        std::forward<Before>(before)();
        std::forward<Submit>(submit)();
        std::forward<Wait>(wait)();
        std::forward<OnSuccess>(success)();
    }
}
