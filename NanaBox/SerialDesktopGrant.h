#pragma once

#include <string>

namespace NanaBox::SerialDesktopGrant
{
    enum class Decision { Busy, OtherAccount, Keep, Set, Clear };

    template <typename Json>
    Decision Decide(Json const& profile, std::string const& caller, bool allow)
    {
        auto const& pid = profile.at("ProcessId");
        if (profile.at("Phase") != "Stopped" || !pid.is_number_integer() || pid != 0 ||
            profile.at("PendingAction") != "")
            return Decision::Busy;
        auto const current = profile.value("SerialDesktopSid", std::string());
        if (caller.empty() || (!current.empty() && current != caller))
            return Decision::OtherAccount;
        if (allow) return current.empty() ? Decision::Set : Decision::Keep;
        return current.empty() ? Decision::Keep : Decision::Clear;
    }
}
