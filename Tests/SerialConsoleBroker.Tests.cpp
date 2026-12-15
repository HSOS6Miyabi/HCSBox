// Windows x64 developer prompt: cl /nologo /std:c++20 /EHsc Tests\SerialConsoleBroker.Tests.cpp Ole32.lib
// Run SerialConsoleBroker.Tests.exe. Uses only randomly named local test pipes.
#include "../NanaBox/SerialConsoleBroker.h"
#include <objbase.h>
#include <cstdio>
#include <stdexcept>

static bool Observe(std::wstring const& api, std::string const& expected)
{
    HANDLE pipe = CreateFileW((api + L".status").c_str(), GENERIC_READ, 0, nullptr,
        OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    bool matched = false;
    std::string received;
    for (unsigned i = 0; i < 250 && !matched; ++i)
    {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) break;
        if (available)
        {
            DWORD read = 0;
            char buffer[128]{};
            if (!ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr)) break;
            received.append(buffer, read);
            matched = received.find(expected + "\n") != std::string::npos;
        }
        if (!matched) Sleep(10);
    }
    CloseHandle(pipe);
    return matched;
}

int main()
{
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 40)) return 1;
    std::wstring base = LR"(\\.\pipe\HCSBox.SerialTest.)";
    base += name;
    NanaBox::SerialConsoleBroker first, second, invalid;
    first.Start(base + L".1");
    second.Start(base + L".2");
    auto one = first.ApiPath(), two = second.ApiPath();
    if (one.empty() || two.empty() || one == two) return 2;
    if (!Observe(one, "missing") || !Observe(two, "missing")) return 3;
    first.Pause(true);
    if (!Observe(one, "paused") || !Observe(two, "missing")) return 4;
    first.Pause(false);
    if (first.ApiPath() != one || !Observe(one, "missing")) return 5;
    invalid.Start(one);
    if (!invalid.ApiPath().empty()) return 6;
    first.Stop();
    if (!first.ApiPath().empty() || !Observe(two, "missing")) return 7;
    std::puts("Serial relay tests passed.");
    return 0;
}
