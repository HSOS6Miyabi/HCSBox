"""Extract and run the production NPAddConnection3 polling loop with fake effects.

This test never loads the provider DLL or calls MPR, WinFsp
Launcher, a service, or the network. Only chrono spelling/budget are adapted to
a deterministic fake clock; the state-machine loop itself comes verbatim from
GuestFilesystemNetworkProvider.cpp.
"""
from __future__ import annotations

import pathlib
import argparse
import shutil
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "GuestTool" / "GuestFilesystemNetworkProvider.cpp"


def production_loop() -> str:
    text = SOURCE.read_text(encoding="utf-8")
    begin = text.index(
        "auto deadline=Clock::now()+std::chrono::milliseconds(Hosted::BootstrapInitializationBudgetMilliseconds);",
        text.index("DWORD APIENTRY NPAddConnection3("),
    )
    end_marker = "return ConnectionFailure(ERROR_TIMEOUT);"
    end = text.index(end_marker, begin) + len(end_marker)
    loop = text[begin:end]

    # Adapt the duration vocabulary and shorten the budget for deterministic
    # tests. Control-flow statements and state transitions are unchanged.
    loop = loop.replace("Hosted::BootstrapInitializationBudgetMilliseconds", "1200")
    loop = loop.replace(
        "std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now())",
        "(deadline-Clock::now())",
    )
    loop = loop.replace("std::chrono::milliseconds", "Clock::Duration")
    return loop


CPP_PREFIX = r'''#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using DWORD = unsigned long;
using HMODULE = void*;
constexpr DWORD WN_SUCCESS = 0;
constexpr DWORD WN_NET_ERROR = 2;
constexpr DWORD ERROR_RETRY = 1237;
constexpr DWORD ERROR_TIMEOUT = 1460;
constexpr DWORD ERROR_ALREADY_EXISTS = 183;

struct Clock {
    struct Duration {
        long long Milliseconds;
        long long count() const { return Milliseconds; }
        friend bool operator<(Duration left, Duration right) { return left.Milliseconds < right.Milliseconds; }
    };
    struct TimePoint { long long Milliseconds; };
    static inline long long Ticks = 0;
    static TimePoint now() { return {Ticks}; }
    friend TimePoint operator+(TimePoint point, Duration duration) { return {point.Milliseconds + duration.Milliseconds}; }
    friend Duration operator-(TimePoint left, TimePoint right) { return {left.Milliseconds - right.Milliseconds}; }
    friend bool operator<(TimePoint left, TimePoint right) { return left.Milliseconds < right.Milliseconds; }
    friend bool operator>=(TimePoint left, TimePoint right) { return left.Milliseconds >= right.Milliseconds; }
};
void Sleep(DWORD value) { Clock::Ticks += value; }

namespace Hosted {
    constexpr DWORD BootstrapInitializationBudgetMilliseconds = 90000;
    struct BootstrapStatus { bool InstancePresent=false, Initialized=false, Completed=false; };
    struct Plan {
        std::vector<BootstrapStatus> Results;
        std::size_t Cursor=0;
        std::vector<std::pair<std::string,std::string>> Queries;
    };
    static Plan* Current = nullptr;
    BootstrapStatus QueryBootstrap(HMODULE, std::string const& profile, std::string const& instance) {
        Current->Queries.emplace_back(profile, instance);
        if (Current->Results.empty()) return {};
        if (Current->Cursor >= Current->Results.size()) return Current->Results.back();
        return Current->Results[Current->Cursor++];
    }
}

namespace NanaBox::WinFsp {
    struct LauncherError {
        long Status;
        DWORD Error;
    };
}

struct Item { int Generation=1; friend bool operator!=(Item a, Item b) { return a.Generation != b.Generation; } };
struct Mapping { std::string Profile, Instance; };
struct Share { std::wstring Remote=L"\\\\vm$\\share"; };
struct Plan {
    Hosted::Plan Query;
    Item Fresh{1};
    bool MutateOnResolve=false;
    int ResolveCalls=0;
    int Starts=0;
    int PublishedCalls=0;
    std::vector<bool> Published{true,true,true};
    bool ThrowAlreadyExists=false;
    int ThrowOnStart=0;
    std::vector<Mapping> StartMappings;
};
static Plan* Current = nullptr;

Item Resolve(std::wstring const&, Clock::TimePoint) {
    ++Current->ResolveCalls;
    return Current->MutateOnResolve ? Item{2} : Current->Fresh;
}
Mapping Profile(Item item) {
    return {"profile-"+std::to_string(item.Generation), "instance-"+std::to_string(item.Generation)};
}
void StartProfile(HMODULE, Mapping const& mapping) {
    ++Current->Starts;
    Current->StartMappings.push_back(mapping);
    if (Current->ThrowAlreadyExists) throw NanaBox::WinFsp::LauncherError{0,ERROR_ALREADY_EXISTS};
    if (Current->ThrowOnStart) throw std::runtime_error("injected start failure");
}
bool SharePublished(HMODULE, std::wstring const&) {
    auto index=static_cast<std::size_t>(Current->PublishedCalls++);
    return index<Current->Published.size() && Current->Published[index];
}
DWORD ConnectionFailure(DWORD value) { return value; }

DWORD Run(Plan& plan) {
    Current=&plan; Hosted::Current=&plan.Query; Clock::Ticks=0;
    Item item{1}; Mapping mapping=Profile(item); Share share{};
    std::wstring remote=L"\\\\vm$\\share", ConnectionStage;
    HMODULE module=reinterpret_cast<HMODULE>(1);
'''

CPP_SUFFIX = r'''
    return WN_SUCCESS;
}

void Check(bool value, char const* message) { if (!value) throw std::runtime_error(message); }
int main() {
    try {
        {
            Plan p; p.Query.Results={{true,true,true},{false,false,false},{true,true,false},{true,true,false}};
            auto result=Run(p);
            Check(result==WN_SUCCESS,"old completed -> absent -> initialized should become ready");
            Check(p.Starts==1,"old completed must not trigger a premature start");
            Check(p.Query.Results.size()==p.Query.Cursor,"expected exactly four production QueryBootstrap calls");
        }
        {
            Plan p; p.Query.Results={{false,false,false},{true,true,false},{true,true,false},{true,true,false}};
            p.ThrowAlreadyExists=true;
            auto result=Run(p);
            Check(result==WN_SUCCESS,"LauncherAlreadyExists followed by active initialized instance should be observed");
            Check(p.Starts==1,"LauncherAlreadyExists race must still attempt start only once");
            Check(p.Query.Cursor==4,"LauncherAlreadyExists path must re-query ownership/status before retry");
        }
        {
            Plan p; p.Query.Results={{false,false,false}}; p.MutateOnResolve=true;
            auto result=Run(p);
            Check(result==ERROR_RETRY,"changed authorized share must return retry");
            Check(p.Starts==0,"share mutation must reject before StartProfile");
        }
        {
            Plan p; p.Query.Results={{false,false,false},{false,false,false}};
            auto result=Run(p);
            Check(result==WN_NET_ERROR,"second absence after the one allowed start must fail");
            Check(p.Starts==1,"second absence must not start a second instance");
        }
        {
            Plan p; p.Query.Results={{false,false,false},{true,true,true}};
            auto result=Run(p);
            Check(result==WN_NET_ERROR,"bootstrap that exits before readiness must fail");
            Check(p.Starts==1,"a completed new bootstrap must not trigger a second launch");
            Check(p.PublishedCalls==0,"completed bootstrap must not probe the published share");
        }
        {
            Plan p; p.Query.Results={{true,true,false},{true,true,true}};
            auto result=Run(p);
            Check(result==ERROR_TIMEOUT,"completed bootstrap must invalidate earlier publication");
            Check(p.Starts==0,"a completed instance still present must not cause a new launch");
            Check(p.PublishedCalls==1,"readiness probe must reject the completed instance");
        }
        {
            Plan p; p.Query.Results={{true,true,false}};
            p.Published={true,false,true,true};
            auto result=Run(p);
            Check(result==WN_SUCCESS,"publication lost on readback must be retried");
            Check(p.Starts==0,"transient publication loss must not replace a live bootstrap");
            Check(p.PublishedCalls==4 && p.ResolveCalls==2,
                "retry must revalidate both publication and share");
        }
        {
            Plan p; p.Query.Results={{true,false,false},{true,false,false},{true,false,false}};
            auto result=Run(p);
            Check(result==ERROR_TIMEOUT,"persistently starting instance must exhaust bounded wait");
            Check(p.Starts==0,"timeout without proven absence must not launch");
            Check(Clock::Ticks>=1200,"fake clock must reach the shortened production-loop deadline");
        }
        std::cout << "PASS: extracted production reconnect loop lifecycle fixtures\n";
        return 0;
    } catch (std::exception const& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
'''


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output-directory",
        type=pathlib.Path,
        help="external directory for generated C++ and executable (defaults to a new temporary directory)",
    )
    args = parser.parse_args()
    output = args.output_directory or pathlib.Path(tempfile.mkdtemp(prefix="nanabox-provider-reconnect-"))
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)

    generated = output / "GuestFilesystemProviderReconnect.Tests.cpp"
    executable = output / "GuestFilesystemProviderReconnect.Tests.exe"
    generated.write_text(CPP_PREFIX + production_loop() + CPP_SUFFIX, encoding="utf-8")
    msvc = shutil.which("cl.exe") or shutil.which("cl")
    gnu = shutil.which("g++.exe") or shutil.which("g++")
    if msvc:
        command = [msvc, "/nologo", "/std:c++20", "/EHsc", "/W4", "/WX", str(generated), f"/Fe:{executable}"]
    elif gnu:
        command = [gnu, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(generated), "-o", str(executable)]
    else:
        raise RuntimeError("A C++20 compiler (MSVC or g++) is required")
    subprocess.run(command, cwd=output, check=True)
    subprocess.run([str(executable)], cwd=output, check=True)
    print(f"Provider reconnect fixture output: {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
