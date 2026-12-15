#pragma once
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace NanaBox::ManagedPowerDelegation
{
    inline constexpr std::uint64_t MaxLifetime = 90 * 24 * 60 * 60;
    inline constexpr unsigned MaxGrants = 32;

    template<class J>
    void Fields(J const& object, std::initializer_list<char const*> names)
    {
        if (!object.is_object() || object.size() != names.size())
            throw std::invalid_argument("Unexpected managed power fields");
        for (auto name : names)
            if (!object.contains(name)) throw std::invalid_argument("Missing managed power field");
    }

    template<class J>
    std::uint64_t Number(J const& value)
    {
        if (!value.is_number_unsigned() && (!value.is_number_integer() || value.template get<std::int64_t>() < 0))
            throw std::invalid_argument("Invalid managed power number");
        return value.template get<std::uint64_t>();
    }

    template<class J>
    J Policy(J const& profile)
    {
        if (!profile.contains("ManagedPowerDelegation"))
            return {{"Revision", std::uint64_t{0}}, {"Grants", J::array()}};
        auto value = profile.at("ManagedPowerDelegation");
        Fields(value, {"Revision", "Grants"});
        if (!Number(value.at("Revision"))) throw std::invalid_argument("Missing managed power revision");
        auto const& array = value.at("Grants");
        if (!array.is_array() || array.size() > MaxGrants)
            throw std::invalid_argument("Invalid managed power grants");
        std::string previous;
        for (auto const& grant : array)
        {
            Fields(grant, {"Sid", "Start", "Stop", "IssuedUnix", "ExpiresUnix"});
            auto sid = grant.at("Sid").template get<std::string>();
            auto issued = Number(grant.at("IssuedUnix")), expires = Number(grant.at("ExpiresUnix"));
            if (sid.empty() || sid <= previous || !issued || expires <= issued || expires - issued > MaxLifetime ||
                !grant.at("Start").is_boolean() || !grant.at("Stop").is_boolean() ||
                (!grant.at("Start").template get<bool>() && !grant.at("Stop").template get<bool>()))
                throw std::invalid_argument("Invalid managed power grant");
            previous = std::move(sid);
        }
        return value;
    }

    // The administrator route supplies a canonical SID and the server clock.
    // Return a new value; no mutation is visible until the catalog commits it.
    template<class J>
    J Change(J const& profile, std::string const& sid, std::uint64_t expectedRevision,
        std::uint64_t now, std::uint64_t expiry, bool start, bool stop)
    {
        auto policy = Policy(profile);
        if (sid.empty() || !now || Number(policy.at("Revision")) != expectedRevision ||
            expectedRevision == (std::numeric_limits<std::uint64_t>::max)())
            throw std::invalid_argument("Managed power grants changed; read the current revision");
        if ((start || stop) ? (expiry <= now || expiry - now > MaxLifetime) : expiry != 0)
            throw std::invalid_argument("Invalid managed power grant duration");
        J replacement = J::array();
        for (auto const& grant : policy.at("Grants"))
            if (grant.at("Sid") != sid && Number(grant.at("ExpiresUnix")) > now) replacement.push_back(grant);
        if (start || stop)
            replacement.push_back({{"Sid", sid}, {"Start", start}, {"Stop", stop}, {"IssuedUnix", now}, {"ExpiresUnix", expiry}});
        if (replacement.size() > MaxGrants) throw std::invalid_argument("Too many managed power grants");
        std::sort(replacement.begin(), replacement.end(),
            [](J const& a, J const& b) { return a.at("Sid") < b.at("Sid"); });
        return {{"Revision", expectedRevision + 1}, {"Grants", std::move(replacement)}};
    }

    // Pure decision check for a future separate authenticated RPC endpoint.
    // 'observed' must be produced by the runtime owner under admission locking,
    // not by the caller or from cached catalog phase. Re-read the protected grant
    // and atomically reserve the next request sequence before admitting work.
    template<class J>
    bool Permits(J const& request, J const& profile, J const& observed,
        std::string const& authenticatedSid, std::uint64_t now)
    {
        Fields(request, {"Version", "VmId", "Verb", "GrantRevision", "ExpectedSequence",
            "RuntimeId", "Generation"});
        if (Number(request.at("Version")) != 1 || !now || authenticatedSid.empty() ||
            profile.contains("RuntimeRole") || profile.contains("ForcedStopTarget")) return false;
        auto const verb = request.at("Verb").template get<std::string>();
        if (verb != "Start" && verb != "Stop") return false;
        auto const id = request.at("VmId").template get<std::string>();
        if (id.empty() || profile.at("Id") != id || observed.at("VmId") != id) return false;
        auto const sequence = Number(request.at("ExpectedSequence"));
        if (sequence == (std::numeric_limits<std::uint64_t>::max)() || sequence != Number(profile.at("RequestSequence")) || sequence != Number(observed.at("Sequence")) ||
            !profile.at("PendingAction").template get<std::string>().empty() || !observed.at("Verified").template get<bool>())
            return false;
        auto const runtime = request.at("RuntimeId").template get<std::string>();
        auto const generation = Number(request.at("Generation"));
        if (observed.at("RuntimeId") != runtime || Number(observed.at("Generation")) != generation)
            return false;
        auto const phase = observed.at("State").template get<std::string>();
        if (verb == "Start" ? (phase != "Stopped" || !runtime.empty() || generation != 0) :
            ((phase != "Running" && phase != "Paused") || runtime.empty() || !generation)) return false;
        auto policy = Policy(profile);
        if (Number(policy.at("Revision")) != Number(request.at("GrantRevision"))) return false;
        for (auto const& grant : policy.at("Grants"))
            if (grant.at("Sid") == authenticatedSid && Number(grant.at("IssuedUnix")) <= now &&
                Number(grant.at("ExpiresUnix")) > now)
                return grant.at(verb).template get<bool>();
        return false;
    }
}
