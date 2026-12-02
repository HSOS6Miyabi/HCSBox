#include "HcsProcessStreams.h"
#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;
    unsigned HookCalls = 0;
    unsigned FailAtCall = 0;

    void Check(bool value, char const* message)
    {
        ++Checks;
        if (!value)
        {
            ++Failures;
            std::fprintf(stderr, "FAIL: %s\n", message);
        }
    }

    bool IsOpen(HANDLE handle)
    {
        DWORD flags = 0;
        return handle && handle != INVALID_HANDLE_VALUE && ::GetHandleInformation(handle, &flags);
    }

    bool WaitClosed(HANDLE handle, DWORD timeoutMilliseconds = 3000)
    {
        auto const deadline = ::GetTickCount64() + timeoutMilliseconds;
        do
        {
            if (!IsOpen(handle)) return true;
            ::Sleep(10);
        } while (::GetTickCount64() < deadline);
        return !IsOpen(handle);
    }

    void FailThirdWorker(bool writer)
    {
        ++HookCalls;
        if (HookCalls == FailAtCall)
        {
            if (writer) throw std::runtime_error("injected worker startup failure on unexpected writer");
            // For the third-worker case, give the stdout reader time to enter
            // its blocking ReadFile before rolling back both prior workers.
            if (FailAtCall == 3) ::Sleep(150);
            throw std::runtime_error("injected worker startup failure");
        }
    }

    void CloseInformationRemainder(HCS_PROCESS_INFORMATION& information) noexcept
    {
        for (auto handle : {information.StdInput, information.StdOutput, information.StdError})
        {
            if (handle && handle != INVALID_HANDLE_VALUE) ::CloseHandle(handle);
        }
        information = {};
    }
    bool RunFaultScenario(unsigned failAtCall)
{
    HANDLE inputRead = nullptr, inputWrite = nullptr;
    HANDLE outputRead = nullptr, outputWrite = nullptr;
    HANDLE errorRead = nullptr, errorWrite = nullptr;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, FALSE};
    if (!::CreatePipe(&inputRead, &inputWrite, &attributes, 0) ||
        !::CreatePipe(&outputRead, &outputWrite, &attributes, 0) ||
        !::CreatePipe(&errorRead, &errorWrite, &attributes, 0))
    {
        std::fprintf(stderr, "CreatePipe failed: %lu\n", ::GetLastError());
        Check(false, "anonymous pipe setup succeeds");
        for (auto handle : {inputRead, inputWrite, outputRead, outputWrite, errorRead, errorWrite})
            if (handle) ::CloseHandle(handle);
        return false;
    }

    auto const ownedInput = inputWrite;
    auto const ownedOutput = outputRead;
    auto const errorHandle = errorRead;
    HCS_PROCESS_INFORMATION information{};
    information.ProcessId = 1234; // Mock metadata only; no process is launched.
    information.StdInput = inputWrite;
    information.StdOutput = outputRead;
    information.StdError = errorRead;

    bool injected = false;
    auto const started = std::chrono::steady_clock::now();
    {
        NanaBox::HcsWorkflows::ProcessStreams streams;
        HookCalls = 0;
        FailAtCall = failAtCall;
        NanaBox::HcsWorkflows::ProcessStreams::BeforeWorkerThreadForTest = &FailThirdWorker;
        try
        {
            streams.Adopt(information);
        }
        catch (std::runtime_error const& error)
        {
            injected = std::string(error.what()) == "injected worker startup failure";
        }
        catch (...)
        {
            injected = false;
        }
        NanaBox::HcsWorkflows::ProcessStreams::BeforeWorkerThreadForTest = nullptr;

        Check(injected, failAtCall == 2 ? "Adopt propagates output worker startup failure" : "Adopt propagates stderr worker startup failure");
        Check(HookCalls == failAtCall, "fault fired after the selected worker took ownership");
        Check(information.StdInput == nullptr && information.StdOutput == nullptr,
              "transferred input and stdout handles are removed from HCS information");
        if (failAtCall == 2)
        {
            Check(information.StdError == errorHandle && IsOpen(errorHandle),
                  "stderr not reached by Adopt remains caller-owned");
        }
        else
        {
            Check(information.StdError == nullptr && !IsOpen(errorHandle),
                  "failing stderr worker settles its already-transferred handle");
        }

        auto const streamStatus = streams.Read(0, 0);
        Check(!streamStatus.at("Stdout").at("Available").get<bool>() &&
              !streamStatus.at("Stderr").at("Available").get<bool>(),
              "failed adoption leaves no published stream workers");

        CloseInformationRemainder(information);
        Check(information.StdInput == nullptr && information.StdOutput == nullptr && information.StdError == nullptr,
              "caller cleanup clears the remaining HCS information");
        Check(WaitClosed(errorHandle), failAtCall == 2 ? "caller cleanup closes untransferred stderr" : "transferred stderr remains closed after caller cleanup");

        // The helper already stopped both transferred workers during rollback.
        // A caller may still stop again during Release or destruction.
        streams.Stop();
        streams.Stop();
    }

    auto const elapsed = std::chrono::steady_clock::now() - started;
    Check(elapsed < std::chrono::seconds(12), "partial worker cleanup remains bounded");

    // If a driver ever forced the helper's bounded detach path, closing these
    // peers lets the detached workers finish while their shared pipe state owns
    // the transferred handles.
    if (outputWrite) { ::CloseHandle(outputWrite); outputWrite = nullptr; }
    if (errorWrite) { ::CloseHandle(errorWrite); errorWrite = nullptr; }
    Check(WaitClosed(ownedInput), "transferred stdin handle is closed once by its worker");
    Check(WaitClosed(ownedOutput), "transferred stdout handle is closed after worker settlement");

    if (inputRead) ::CloseHandle(inputRead);
    if (outputWrite) ::CloseHandle(outputWrite);
    if (errorWrite) ::CloseHandle(errorWrite);

    return Failures == 0;
}
}

int main()
{
    bool secondWorker = RunFaultScenario(2);
    bool thirdWorker = RunFaultScenario(3);

    std::printf("HcsProcessStreams partial-adopt fixture: %u checks, %u failures\n", Checks, Failures);
    return Failures || !secondWorker || !thirdWorker ? 1 : 0;
}
