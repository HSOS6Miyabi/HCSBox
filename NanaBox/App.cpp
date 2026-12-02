#include "pch.h"

#include "App.h"

#include <Mile.Xaml.h>
#include <cwchar>
#include <shellapi.h>
#include <string>

namespace winrt::NanaBox::implementation
{
    App::App()
    {
        // Workaround for unhandled exception at twinapi.appcore.dll
        // Fixes: https://github.com/M2Team/NanaZip/issues/400
        this->AddRef();
        winrt::check_hresult(::MileXamlGlobalInitialize());
        bool diagnosticTestMode = false;
        int argumentCount = 0;
        if (auto arguments = ::CommandLineToArgvW(::GetCommandLineW(), &argumentCount))
        {
            for (int index = 1; index < argumentCount; ++index)
                if (!::_wcsicmp(arguments[index], L"--test-quickstart") ||
                    !::_wcsicmp(arguments[index], L"--edit-config-test")) diagnosticTestMode = true;
            ::LocalFree(arguments);
        }
        wchar_t diagnosticPath[32768]{};
        auto diagnosticLength = ::GetEnvironmentVariableW(L"NANABOX_XAML_DIAGNOSTIC_LOG", diagnosticPath, ARRAYSIZE(diagnosticPath));
        if (diagnosticTestMode && diagnosticLength > 3 && diagnosticLength < ARRAYSIZE(diagnosticPath) &&
            diagnosticPath[1] == L':' && (diagnosticPath[2] == static_cast<wchar_t>(92) || diagnosticPath[2] == L'/'))
        {
            this->UnhandledException([path = std::wstring(diagnosticPath)](auto const&, winrt::Windows::UI::Xaml::UnhandledExceptionEventArgs const& args) noexcept
            {
                // Keep the exception unhandled. CI needs its original HRESULT and
                // XAML message before the stowed-exception fail-fast ends the app.
                try
                {
                    wchar_t prefix[128]{};
                    ::swprintf_s(prefix, ARRAYSIZE(prefix), L"Process=%lu Thread=%lu HRESULT=0x%08X\r\n",
                        ::GetCurrentProcessId(), ::GetCurrentThreadId(), static_cast<unsigned>(args.Exception().value));
                    auto text = winrt::to_string(std::wstring(prefix) + args.Message().c_str() + L"\r\n");
                    winrt::file_handle log(::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                    if (log)
                    {
                        DWORD written = 0;
                        ::WriteFile(log.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
                        ::FlushFileBuffers(log.get());
                    }
                }
                catch (...) {} // Diagnostics must preserve the original failure.
            });
        }
    }

    void App::Close()
    {
        this->Exit();
        ::MileXamlGlobalUninitialize();
    }
}
