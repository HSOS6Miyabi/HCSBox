#pragma once

#include <Windows.h>
#include <cwchar>
#include <string_view>

namespace NanaBox
{
    inline bool IsCommandLineHelp(wchar_t const* Argument) noexcept
    {
        return 0 == ::_wcsicmp(Argument, L"--help") ||
            0 == ::_wcsicmp(Argument, L"-h") ||
            0 == ::wcscmp(Argument, L"/?") || 0 == ::wcscmp(Argument, L"?");
    }
    // The GUI subsystem may have inherited redirected handles. Preserve these
    // before considering attaching to an existing parent console; never create
    // a console, initialize XAML or invoke the normal elevation path for help.
    inline int RunCommandLineHelp(int ArgumentCount) noexcept
    {
        if (ArgumentCount != 2)
            return ERROR_INVALID_PARAMETER;

        auto Output = ::GetStdHandle(STD_OUTPUT_HANDLE);
        if (!Output || Output == INVALID_HANDLE_VALUE)
        {
            if (!::AttachConsole(ATTACH_PARENT_PROCESS) &&
                ::GetLastError() != ERROR_ACCESS_DENIED)
                return static_cast<int>(::GetLastError());
            Output = ::GetStdHandle(STD_OUTPUT_HANDLE);
        }
        if (!Output || Output == INVALID_HANDLE_VALUE)
            return ERROR_INVALID_HANDLE;

        constexpr std::string_view Help =
            "NanaBox command line\r\n"
            "Usage:\r\n"
            "  NanaBox.exe                   Open the normal welcome page\r\n"
            "  NanaBox.exe <configuration.7b> Open a configuration normally\r\n"
            "  NanaBox.exe --check-config <input.7b> <new-report.json>\r\n"
            "      Validate typed configuration without UAC or starting a VM.\r\n"
            "      Use local fixed-volume files; the report must be new.\r\n"
            "  NanaBox.exe --help | -h | /? | ?  Show this help (no UAC or VM)\r\n"
            "\r\n"
            "Quote paths containing spaces. Normal startup may prompt for\r\n"
            "administrator permission. Use the application documentation\r\n"
            "for runtime-management operations.\r\n";
        DWORD Written = 0;
        if (!::WriteFile(Output, Help.data(), static_cast<DWORD>(Help.size()),
            &Written, nullptr))
            return static_cast<int>(::GetLastError());
        return Written == static_cast<DWORD>(Help.size()) ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
    }
}
