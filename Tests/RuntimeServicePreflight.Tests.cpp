// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/RuntimeServicePreflight.h"

#include <iostream>
#include <stdexcept>

int main()
{
    using NanaBox::RuntimeServicePreflight::Allowed;
    unsigned checks = 0;
    auto require = [&](bool complete, bool hasService, std::string_view state, bool live,
        bool install, bool upgrade, char const* description)
    {
        auto result = Allowed(complete, hasService, state, live);
        if (result.Install != install || result.Upgrade != upgrade) throw std::runtime_error(description);
        ++checks;
    };
    require(false, false, {}, false, false, false, "failure is not absence");
    require(true, false, {}, false, true, false, "complete absence only permits installation");
    require(true, true, "Stopped", false, true, false, "verified stopped service permits install only");
    require(true, true, "Running", true, false, true, "running and live-matched service permits confirmed upgrade only");
    require(true, true, "Running", false, false, false, "unknown or mismatched live image is not actionable");
    require(true, true, "Transitioning", true, false, false, "transition never submits service install or upgrade");
    require(true, true, "Unfamiliar", true, false, false, "future unrecognized state fails closed");
    require(false, true, "Running", true, false, true, "unrelated unavailable service does not invalidate an exact selected witness");
    require(false, true, "Running", false, false, false, "catalog presence cannot replace a live witness");
    std::cout << checks << " runtime service preflight policy checks passed\n";
}
