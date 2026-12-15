// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <memory>
#include <stdexcept>
#include <utility>

namespace NanaBox
{
    // Exactly one NOT_FOUND result with no returned object proves absence.
    // Success is still contradictory when the native handle is null.
    template<class Result>
    bool NativeColdStartAbsent(Result status, Result notFound, bool returnedObject) noexcept
    {
        return status == notFound && !returnedObject;
    }

    // The proof constructor must lock the exact VM and verify native absence.
    // Recheck the same identity after the read-only file/chain inspection,
    // before consuming the one-use ticket. Keep the proof alive across both
    // observations and until the runtime retains the same owner mutex.
    template<class Proof, class Configuration, class Inspect, class Authorize>
    auto PinColdStartAdmission(Configuration const& configuration, Inspect&& inspect, Authorize&& authorize)
    {
        auto proof = std::make_unique<Proof>(configuration);
        std::forward<Inspect>(inspect)();
        proof->VerifyAbsent();
        std::forward<Authorize>(authorize)();
        return proof;
    }
}
