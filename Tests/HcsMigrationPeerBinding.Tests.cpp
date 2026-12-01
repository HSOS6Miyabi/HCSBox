#include "pch.h"
#include "HcsMigrationPeerEnrollment.h"
#include <iostream>
#include <stdexcept>

using NanaBox::HcsMigration::Json;
using NanaBox::HcsMigration::PeerBinding;

namespace
{
    int Checks = 0;
    int Failures = 0;
    constexpr char Session[] = "11111111-1111-4111-8111-111111111111";
    constexpr char SourceRuntime[] = "22222222-2222-4222-8222-222222222222";
    constexpr char SourceNamespace[] = "33333333-3333-4333-8333-333333333333";
    constexpr char SourceKernel[] = "44444444-4444-4444-8444-444444444444";
    constexpr char Target[] = "55555555-5555-4555-8555-555555555555";
    constexpr char TargetNamespace[] = "66666666-6666-4666-8666-666666666666";
    constexpr char TargetKernel[] = "77777777-7777-4777-8777-777777777777";

    void Check(bool condition, char const* label)
    {
        ++Checks;
        if (!condition) { ++Failures; std::cerr << "FAIL: " << label << '\n'; }
    }

    template<class Fn> void Reject(char const* label, Fn&& operation)
    {
        bool rejected = false;
        try { operation(); } catch (...) { rejected = true; }
        Check(rejected, label);
    }

    Json BindingJson()
    {
        return {{"SessionId", Session}, {"SourceRuntimeId", SourceRuntime},
            {"SourceNamespaceId", SourceNamespace}, {"SourceKernelId", SourceKernel},
            {"TargetId", Target}, {"TargetNamespaceId", TargetNamespace},
            {"TargetKernelId", TargetKernel}, {"NativeSessionId", 42}};
    }

    void ValidBindingRoundTrips()
    {
        auto binding = PeerBinding::Parse(BindingJson());
        Check(binding.SessionId == Session && binding.SourceRuntimeId == SourceRuntime &&
            binding.SourceNamespaceId == SourceNamespace && binding.SourceKernelId == SourceKernel &&
            binding.TargetId == Target && binding.TargetNamespaceId == TargetNamespace &&
            binding.TargetKernelId == TargetKernel && binding.NativeSessionId == 42,
            "all migration binding identities parsed");
        Check(PeerBinding::Parse(binding.Describe()).Describe() == binding.Describe(),
            "migration binding JSON round-trip is stable");
        auto maxSession = BindingJson(); maxSession["NativeSessionId"] = std::uint64_t(UINT32_MAX);
        Check(PeerBinding::Parse(maxSession).NativeSessionId == UINT32_MAX,
            "NativeSessionId uint32 maximum is accepted");
    }

    void BindingShapeAndIdentityAreStrict()
    {
        auto value = BindingJson(); value["Extra"] = nullptr;
        Reject("unknown binding field is rejected", [&] { (void)PeerBinding::Parse(value); });
        value = BindingJson(); value.erase("SourceNamespaceId");
        Reject("missing binding field is rejected", [&] { (void)PeerBinding::Parse(value); });
        value = BindingJson(); value["SourceKernelId"] = value["TargetKernelId"];
        Reject("source and target kernel identities must differ", [&] { (void)PeerBinding::Parse(value); });
        for (auto badId : {Json(nullptr), Json(true), Json(17), Json("not-a-guid"), Json("00000000-0000-0000-0000-000000000000")})
        {
            value = BindingJson(); value["TargetId"] = badId;
            Reject("malformed/non-string/zero binding identity is rejected", [&] { (void)PeerBinding::Parse(value); });
        }
        value = BindingJson(); value["SessionId"] = "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA";
        Check(PeerBinding::Parse(value).SessionId == "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
            "uppercase UUID canonicalizes in a binding");
    }

    void NativeSessionIdBoundariesAreStrict()
    {
        for (auto id : {Json(nullptr), Json(true), Json(-1), Json(1.5), Json::parse("4294967296"),
            Json::parse("18446744073709551616")})
        {
            auto value = BindingJson(); value["NativeSessionId"] = id;
            Reject("null/Boolean/negative/fractional/overflow NativeSessionId is rejected",
                [&] { (void)PeerBinding::Parse(value); });
        }
        auto zero = BindingJson(); zero["NativeSessionId"] = 0;
        Reject("zero NativeSessionId is rejected", [&] { (void)PeerBinding::Parse(zero); });
    }
}

int main()
{
    ValidBindingRoundTrips();
    BindingShapeAndIdentityAreStrict();
    NativeSessionIdBoundariesAreStrict();
    std::cout << Checks << " HcsMigration PeerBinding::Parse checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
