// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestCacheReclaimClient.h"

#include <iostream>
#include <limits>
#include <string>

namespace
{
    using nlohmann::json;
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

    json Reply(std::string mode = "DropCache", std::string state = "WaitingForIdle")
    {
        return json{
            {"Nonce", "fixture-nonce"},
            {"Mode", std::move(mode)},
            {"State", std::move(state)},
            {"IdleSeconds", 120},
            {"ReclaimCount", 9},
            {"LastErrorCode", 0}
        };
    }

    void TestAcceptedFieldsAndModes()
    {
        auto parsed = NanaBox::ParseGuestCacheReclaimReply(Reply(), "fixture-nonce", true);
        Check(parsed.has_value(), "accepts a reply with exactly six protocol fields");
        Check(parsed && parsed->Mode == "DropCache" && parsed->State == "WaitingForIdle",
            "returns the validated mode and state");
        Check(parsed && parsed->IdleSeconds == 120 && parsed->ReclaimCount == 9 && parsed->LastErrorCode == 0,
            "returns validated counters");
        Check(NanaBox::ParseGuestCacheReclaimReply(Reply("Disabled"), "fixture-nonce", true).has_value(),
            "enabling accepts Disabled mode");
        Check(NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache"), "fixture-nonce", true).has_value(),
            "enabling accepts DropCache mode");
        Check(NanaBox::ParseGuestCacheReclaimReply(Reply("Disabled"), "fixture-nonce", false).has_value(),
            "disabling accepts Disabled mode");
        Check(!NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache"), "fixture-nonce", false),
            "disabling rejects DropCache mode");
        Check(!NanaBox::ParseGuestCacheReclaimReply(Reply(), "different-nonce", true),
            "rejects a reply with a mismatched nonce");
        auto wrongNonceType = Reply();
        wrongNonceType["Nonce"] = 1;
        Check(!NanaBox::ParseGuestCacheReclaimReply(wrongNonceType, "fixture-nonce", true),
            "rejects a nonstring nonce instead of echoing it");
    }

    void TestKnownStates()
    {
        for (auto const* state : {"Disabled", "WaitingForIdle", "LeaseExpired", "GuestConsentRequired",
            "Unsupported", "Error", "IdleReclaimed"})
        {
            auto reply = NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache", state), "fixture-nonce", true);
            Check(reply && reply->State == state, "accepts a documented state");
        }
        Check(!NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache", "Unknown"), "fixture-nonce", true),
            "rejects an unknown state");
        Check(!NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache", ""), "fixture-nonce", true),
            "rejects an empty state");
        auto consent = NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache", "GuestConsentRequired"), "fixture-nonce", true);
        auto unsupported = NanaBox::ParseGuestCacheReclaimReply(Reply("DropCache", "Unsupported"), "fixture-nonce", true);
        Check(consent && consent->State == "GuestConsentRequired", "accepts guest consent denied status");
        Check(unsupported && unsupported->State == "Unsupported", "accepts unsupported status");
    }

    void TestExactObjectShape()
    {
        auto base = Reply();
        Check(!NanaBox::ParseGuestCacheReclaimReply(json::array(), "fixture-nonce", true), "rejects an array reply");
        Check(!NanaBox::ParseGuestCacheReclaimReply(json(nullptr), "fixture-nonce", true), "rejects a null reply");
        auto extra = base; extra["Extra"] = true;
        Check(!NanaBox::ParseGuestCacheReclaimReply(extra, "fixture-nonce", true), "rejects an extra field");
        for (auto const* field : {"Nonce", "Mode", "State", "IdleSeconds", "ReclaimCount", "LastErrorCode"})
        {
            auto missing = base;
            missing.erase(field);
            Check(!NanaBox::ParseGuestCacheReclaimReply(missing, "fixture-nonce", true), "rejects each missing required field");
        }
    }

    void TestStringTypesAndEnums()
    {
        for (auto const* field : {"Mode", "State"})
        {
            auto bad = Reply(); bad[field] = 1;
            Check(!NanaBox::ParseGuestCacheReclaimReply(bad, "fixture-nonce", true), "rejects nonstring mode/state");
        }
        Check(!NanaBox::ParseGuestCacheReclaimReply(Reply("Unknown"), "fixture-nonce", true), "rejects unknown mode");
    }

    void TestIntegerTypesAndRanges()
    {
        auto checkNumberRejected = [](char const* field, json value, char const* label) {
            auto reply = Reply(); reply[field] = std::move(value);
            Check(!NanaBox::ParseGuestCacheReclaimReply(reply, "fixture-nonce", true), label);
        };
        for (auto const* field : {"IdleSeconds", "ReclaimCount", "LastErrorCode"})
        {
            checkNumberRejected(field, json(-1), "rejects a negative counter");
            checkNumberRejected(field, json(1.5), "rejects a floating point counter");
            checkNumberRejected(field, json(true), "rejects a Boolean counter");
            checkNumberRejected(field, json("1"), "rejects a string counter");
        }
        auto signedValue = Reply(); signedValue["ReclaimCount"] = json::parse("1");
        Check(NanaBox::ParseGuestCacheReclaimReply(signedValue, "fixture-nonce", true).has_value(),
            "accepts nonnegative signed integer counters");
        auto maxCount = Reply(); maxCount["ReclaimCount"] = (std::numeric_limits<std::uint64_t>::max)();
        Check(NanaBox::ParseGuestCacheReclaimReply(maxCount, "fixture-nonce", true).has_value(),
            "accepts maximum unsigned reclaim count");
        auto overflow = Reply(); overflow["ReclaimCount"] = json::parse("18446744073709551616");
        Check(!NanaBox::ParseGuestCacheReclaimReply(overflow, "fixture-nonce", true), "rejects count beyond uint64 range");
        auto maxIdle = Reply(); maxIdle["IdleSeconds"] = 120;
        Check(NanaBox::ParseGuestCacheReclaimReply(maxIdle, "fixture-nonce", true).has_value(), "accepts IdleSeconds 120");
        auto idleOver = Reply(); idleOver["IdleSeconds"] = 121;
        Check(!NanaBox::ParseGuestCacheReclaimReply(idleOver, "fixture-nonce", true), "rejects IdleSeconds above 120");
        auto maxError = Reply(); maxError["LastErrorCode"] = (std::numeric_limits<std::int32_t>::max)();
        Check(NanaBox::ParseGuestCacheReclaimReply(maxError, "fixture-nonce", true).has_value(), "accepts INT32_MAX error code");
        auto errorOver = Reply(); errorOver["LastErrorCode"] = static_cast<std::uint64_t>((std::numeric_limits<std::int32_t>::max)()) + 1;
        Check(!NanaBox::ParseGuestCacheReclaimReply(errorOver, "fixture-nonce", true), "rejects error code above INT32_MAX");
    }
}

int main()
{
    TestAcceptedFieldsAndModes();
    TestKnownStates();
    TestExactObjectShape();
    TestStringTypesAndEnums();
    TestIntegerTypesAndRanges();
    std::cout << Checks << " ParseGuestCacheReclaimReply checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
