// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "ClassicResolutionProbe.h"

#include <iostream>
#include <stdexcept>

namespace
{
    unsigned Checks = 0;
    void Require(bool result, char const* name)
    {
        if (!result) throw std::runtime_error(name);
        ++Checks;
    }
}

int main()
{
    using namespace NanaBox;
    using State = ClassicResolutionProbe::State;

    auto initial = FirstClassicFramebuffer(640, 480);
    Require(initial.Width == 640 && initial.Height == 480, "first presentation uses configured guest size");
    auto invalid = FirstClassicFramebuffer(0, 65535);
    Require(invalid.Width == 1024 && invalid.Height == 768, "invalid configured size falls back");
    auto fit = FitClassicFramebuffer(initial, {2560, 1440}, true);
    Require(fit.Width == 1920 && fit.Height == 1440, "high-DPI viewport keeps guest aspect");
    auto capped = FitClassicFramebuffer(initial, {2560, 1440}, false);
    Require(capped.Width == 640 && capped.Height == 480, "incapable presenter does not enlarge");
    auto widthLimited = FitClassicFramebuffer(initial, {427, 600}, false);
    Require(widthLimited.Width == 427 && widthLimited.Height == 320, "incapable presenter still shrinks");
    auto empty = FitClassicFramebuffer(initial, {0, 200}, false);
    Require(empty.Width == 1 && empty.Height == 1, "zero viewport has safe dimensions");
    auto thin = FitClassicFramebuffer({32768, 1}, {13, 7}, true);
    Require(thin.Width == 13 && thin.Height == 1, "positive subpixel dimension is clamped");
    Require(EffectiveConsoleZoom(250, false) == 100 && EffectiveConsoleZoom(250, true) == 250,
        "per-VM zoom preference survives a temporarily limited presenter");

    ClassicResolutionProbe fixed;
    fixed.Login(100);
    Require(!fixed.Observe(640, 480, 300), "fixed guest reports metrics, not resize consent");
    Require(!fixed.Select(true, 300) && !fixed.Begin(1280, 720, 600), "fixed guest never sends despite explicit mode request");
    Require(fixed.SetResizeAllowed(true), "host policy can explicitly permit changes");
    Require(!fixed.Begin(1280, 720, 1000), "enabling policy does not arm a request");

    ClassicResolutionProbe probe;
    probe.SetResizeAllowed(true);
    probe.Login(100);
    Require(!probe.Observe(1024, 768, 300), "first size is not confirmation");
    Require(!probe.Begin(1280, 720, 300), "saved auto-resolution mode alone never arms");
    Require(probe.Select(true, 300) && !probe.Begin(1280, 720, 499), "explicit selection debounces first request");
    Require(!probe.Begin(9000, 720, 500), "invalid target rejected");
    Require(probe.Begin(1280, 720, 500), "valid current request");
    Require(probe.Status() == State::Pending && probe.NeedsTick(), "waits for authoritative readback");
    Require(!probe.Select(true, 550), "duplicate retry while pending suppressed");
    probe.Login(550);
    Require(!probe.Begin(1366, 768, 1000), "duplicate login does not rearm");
    Require(!probe.Observe(1366, 768, 2000) && !probe.Poll(3499), "wrong size remains pending");
    Require(!probe.Observe(1280, 720, 3500) && probe.Poll(3500), "late matching readback not accepted");
    Require(probe.Status() == State::Unavailable && probe.RetryRequired() && !probe.NeedsTick(), "timeout falls back to fit");

    ClassicResolutionProbe reopened;
    reopened.SetResizeAllowed(true);
    reopened.RestoreRetryRequired(probe.RetryRequired());
    Require(reopened.Status() == State::Unavailable, "persisted fallback restored");
    Require(!reopened.Observe(1024, 768, 4000), "fresh metrics may precede login");
    reopened.Login(4050);
    Require(!reopened.Begin(1280, 720, 5000), "reopening a known failed guest cannot send again");
    Require(reopened.Select(true, 5000) && reopened.RetryRequired(), "explicit retry keeps failure until confirmed");
    Require(!reopened.Begin(1280, 720, 5199) && reopened.Begin(1280, 720, 5200), "explicit retry paced");
    Require(reopened.Observe(1280, 720, 5500), "current exact readback confirms");
    Require(reopened.Status() == State::Confirmed && !reopened.RetryRequired(), "proven resize clears old failure");
    Require(!reopened.Begin(1600, 900, 5699) && reopened.Begin(1600, 900, 5700), "confirmed transport can continue syncing");
    reopened.ResetConnection();
    reopened.Login(6000);
    Require(!reopened.Observe(1280, 720, 6210) && !reopened.Begin(1600, 900, 6300), "prior confirmed transport does not authorize replacement");

    ClassicResolutionProbe interrupted;
    interrupted.SetResizeAllowed(true);
    Require(interrupted.Select(true, 1), "explicit selection may wait for login");
    interrupted.Login(2);
    Require(!interrupted.Observe(-1, 768, 200) && !interrupted.Begin(1280, 720, 202),
        "configured fallback and invalid event are not a first framebuffer observation");
    interrupted.Observe(640, 480, 210);
    Require(interrupted.Begin(1280, 720, 210), "first low-resolution readback admits explicit request");
    interrupted.ResetConnection();
    Require(!interrupted.Poll(5000) && !interrupted.RetryRequired(), "disconnect is not new negative capability evidence");
    interrupted.Login(5000);
    Require(!interrupted.Begin(1280, 720, 5200), "old geometry cannot arm a reconnect");
    interrupted.Observe(640, 480, 5201);
    Require(!interrupted.Begin(1280, 720, 5202), "drop during probe cannot cause a reconnect loop");
    Require(interrupted.Select(true, 5300) && interrupted.Begin(1280, 720, 5500), "new connection permits deliberate retry");
    Require(interrupted.SetResizeAllowed(false), "disabling guest resize takes immediate effect");
    Require(!interrupted.Observe(1280, 720, 5550) && !interrupted.Poll(9999), "disabled policy cannot confirm an old request");
    Require(!interrupted.Select(true, 10000) && !interrupted.Begin(1600, 900, 10300), "disabled policy never emits a retry");
    interrupted.SetResizeAllowed(true);
    Require(!interrupted.Begin(1600, 900, 11000), "re-enabling policy cannot rearm an old request");
    Require(interrupted.Select(true, 12000) && interrupted.Begin(1600, 900, 12200), "new explicit request can be tested");
    Require(interrupted.Select(false, 12400), "switching to local scaling cancels the probe");
    Require(!interrupted.Observe(1600, 900, 12401) && !interrupted.Begin(1920, 1080, 12800), "manual and fit remain local");

    std::cout << Checks << " classic console policy checks passed\n";
}
