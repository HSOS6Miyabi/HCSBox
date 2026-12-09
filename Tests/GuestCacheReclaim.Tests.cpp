// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Exercises cache-reclaim RPC validation through the production Agent::Dispatch.
#define main NanaBoxGuestToolOriginalMain
#include "../GuestTool/GuestTool.cpp"
#undef main

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool condition, char const* label)
    {
        ++Checks;
        if (!condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }

    Json CacheRequest(char const* action, Json settings)
    {
        return Request("GuestMemory", action, std::move(settings));
    }

    Json CacheStatusRequest(std::string const& nonce)
    {
        return CacheRequest("QueryCacheReclaim", {{"Nonce", nonce}});
    }

    Json RenewRequest(std::string const& nonce, Json mode, Json lease)
    {
        return CacheRequest("RenewCacheReclaim", {{"Nonce", nonce}, {"Mode", std::move(mode)},
            {"LeaseSeconds", std::move(lease)}});
    }

    void Reject(Agent& agent, Json const& request, char const* label)
    {
        Check(!agent.Dispatch(request).value("Success", true), label);
    }

    void CheckCacheStatus(Json const& envelope, std::string const& nonce, char const* mode,
        char const* state, char const* label)
    {
        Check(envelope.value("Success", false), label);
        if (!envelope.value("Success", false)) return;
        auto const& data = envelope.at("Data");
        Check(data.is_object() && data.size() == 6, "cache status has exactly six protocol fields");
        Check(data.contains("Nonce") && data.contains("Mode") && data.contains("State") &&
            data.contains("IdleSeconds") && data.contains("ReclaimCount") && data.contains("LastErrorCode"),
            "cache status contains the complete protocol field set");
        Check(data.value("Nonce", std::string()) == nonce, "cache status echoes the request nonce");
        Check(data.value("Mode", std::string()) == mode, "cache status reports the expected mode");
        Check(data.value("State", std::string()) == state, "cache status reports the expected state");
        Check(data.value("IdleSeconds", std::numeric_limits<unsigned>::max()) == 0,
            "cache status starts with zero idle seconds");
        Check(data.value("ReclaimCount", std::numeric_limits<unsigned>::max()) == 0,
            "cache status starts with zero reclaim count");
        Check(data.value("LastErrorCode", std::numeric_limits<unsigned>::max()) == 0,
            "cache status starts without an error");
    }

    void TestCanonicalNonceAndStrictRequestShape(Agent& core, std::string const& nonce)
    {
        CheckCacheStatus(core.Dispatch(CacheStatusRequest(nonce)), nonce, "Disabled", "Disabled",
            "core QueryCacheReclaim succeeds when disabled");

        auto extraSetting = CacheStatusRequest(nonce);
        extraSetting["Settings"]["Path"] = "/tmp/should-not-be-used";
        Reject(core, extraSetting, "cache RPC rejects arbitrary path fields");

        auto extraTopLevel = CacheStatusRequest(nonce);
        extraTopLevel["Extension"] = true;
        Reject(core, extraTopLevel, "cache RPC rejects unexpected top-level fields");

        for (auto const* invalid : {
            "01234567-89AB-cdef-0123-456789abcdef",
            "0123456789ab-cdef-0123-456789abcdef",
            "00000000-0000-0000-0000-000000000000"})
            Reject(core, CacheStatusRequest(invalid), "cache RPC rejects noncanonical or zero UUID nonces");

        Reject(core, CacheStatusRequest(""), "cache RPC rejects an empty nonce");
        Reject(core, CacheRequest("QueryCacheReclaim", {{"Nonce", 7}}),
            "cache RPC rejects a nonstring nonce");
    }

    void TestOptOutDenialAndStrictTypes(Agent& core, std::string const& nonce)
    {
        CheckCacheStatus(core.Dispatch(RenewRequest(nonce, "DropCache", 45)), nonce, "Disabled",
            "GuestConsentRequired", "renewal without AllowCacheReclaim returns a denial status");

        CheckCacheStatus(core.Dispatch(CacheStatusRequest(nonce)), nonce, "Disabled",
            "GuestConsentRequired", "opt-out denial remains observable through QueryCacheReclaim");

        CheckCacheStatus(core.Dispatch(RenewRequest(nonce, "Disabled", 45)), nonce, "Disabled", "Disabled",
            "explicit disable succeeds without cache-reclaim consent");

        Reject(core, RenewRequest(nonce, "DropCache", 45.0),
            "renewal rejects a floating-point lease duration");
        Reject(core, RenewRequest(nonce, "DropCache", 44),
            "renewal rejects a lease duration other than the fixed protocol value");
        Reject(core, RenewRequest(nonce, 1, 45), "renewal rejects a nonstring mode");
        Reject(core, RenewRequest(nonce, "Unsupported", 45), "renewal rejects an unsupported mode");

        auto missing = CacheRequest("RenewCacheReclaim", {{"Nonce", nonce}, {"Mode", "DropCache"}});
        Reject(core, missing, "renewal rejects a missing lease duration");
    }

    void TestNetworkDaemonCannotDispatchCacheActions(std::string const& nonce)
    {
        // Empty state path creates no loopback-routing object or external endpoint.
        Agent network({}, false, true, {}, false, false, false, false, false);
        Reject(network, CacheStatusRequest(nonce), "network daemon rejects cache-reclaim status RPC");
        Reject(network, RenewRequest(nonce, "DropCache", 45),
            "network daemon rejects cache-reclaim renewal RPC");
        Reject(network, CacheRequest("QueryMemory", {{"SampleNonce", "0123456789abcdef0123456789abcdef"}}),
            "network daemon rejects GuestMemory telemetry RPC");
    }

    void TestExistingQueryMemoryShape(Agent& core)
    {
        auto reply = core.Dispatch(CacheRequest("QueryMemory",
            {{"SampleNonce", "0123456789abcdef0123456789abcdef"}}));
        if (!reply.value("Success", false))
        {
            std::cout << "UNSUPPORTED: live QueryMemory unavailable in this Linux environment\n";
            return;
        }

        auto const& data = reply.at("Data");
        bool shape = data.is_object() && (data.size() == 4 || data.size() == 5) &&
            data.contains("TotalBytes") && data.contains("AvailableBytes") && data.contains("BootId") &&
            data.contains("SampleNonce") &&
            (data.size() == 4 || data.contains("HotAddGranularityBytes"));
        Check(shape, "existing QueryMemory reply retains its exact four/five-field shape");
        Check(data.value("SampleNonce", std::string()) == "0123456789abcdef0123456789abcdef",
            "existing QueryMemory reply echoes the sample nonce");
    }
}

int main()
{
    const std::string nonce = "01234567-89ab-cdef-0123-456789abcdef";
    try
    {
        // Never enable cache reclaim here: this keeps the worker and kernel knob inactive.
        Agent core({}, false, false, {}, false, false, false, false, false);
        TestCanonicalNonceAndStrictRequestShape(core, nonce);
        TestOptOutDenialAndStrictTypes(core, nonce);
        TestNetworkDaemonCannotDispatchCacheActions(nonce);
        TestExistingQueryMemoryShape(core);

        std::cout << Checks << " cache-reclaim RPC checks; " << Failures << " failed\n";
        return Failures ? 1 : 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "Guest cache-reclaim RPC test failed: " << error.what() << '\n';
        return 1;
    }
}
