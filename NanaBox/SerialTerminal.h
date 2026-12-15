// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "SerialConsoleBroker.h"
#include <ShlObj.h>
#include <winrt/base.h>
#include <string_view>

namespace NanaBox
{
    inline bool IsSerialBrokerPath(std::wstring_view path) noexcept
    {
        constexpr std::wstring_view prefix = LR"(\\.\pipe\NanaBox.SerialConsole.)";
        return path.size() == prefix.size() + 16 &&
            path.substr(0, prefix.size()) == prefix &&
            path.find_first_not_of(L"0123456789abcdef", prefix.size()) == std::wstring_view::npos;
    }

    class SerialTerminal
    {
        SerialConsoleBroker broker_;

    public:
        ~SerialTerminal() { Close(); }
        void Close() { broker_.Stop(); }
        void Pause(bool paused) { broker_.Pause(paused); }

        void Open(std::wstring const& pipe, unsigned port = 1)
        {
            if (port != 1 && port != 2) throw winrt::hresult_invalid_argument();
            bool const start = broker_.ApiPath().empty() || pipe != currentPipe_;
            try
            {
                if (start)
                {
                    broker_.Pause(false);
                    broker_.Start(pipe);
                    currentPipe_ = pipe;
                }
                OpenBroker(broker_.ApiPath(), port);
            }
            catch (...)
            {
                if (start) Close();
                throw;
            }
        }

        static void OpenBroker(std::wstring const& api, unsigned port)
        {
            if ((port != 1 && port != 2) || !IsSerialBrokerPath(api))
                throw winrt::hresult_invalid_argument();
            PWSTR folder = nullptr;
            winrt::check_hresult(SHGetKnownFolderPath(
                FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &folder));
            std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(folder, CoTaskMemFree);
            std::wstring wt = std::wstring(folder) + LR"(\Microsoft\WindowsApps\wt.exe)";
            std::wstring exe(32768, L'\0');
            DWORD size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
            if (!size || size >= exe.size()) winrt::throw_last_error();
            exe.resize(size);
            std::wstring systemDirectory(32768, L'\0');
            UINT length = GetSystemDirectoryW(systemDirectory.data(), static_cast<UINT>(systemDirectory.size()));
            if (!length || length >= systemDirectory.size()) winrt::throw_last_error();
            systemDirectory.resize(length);
            // WT treats semicolons as separators. cmd expands % even inside quotes.
            // Reject shell syntax even if WT strips quotes from single-word paths.
            if (exe.find_first_of(L";%&|<>^\"\r\n") != std::wstring::npos ||
                systemDirectory.find(L';') != std::wstring::npos)
                throw winrt::hresult_invalid_argument();

            // WT owns a pseudoconsole. Keep a console parent alive for the GUI
            // subsystem child so AttachConsole can join that pseudoconsole.
            // The configured VM pipe never enters the command line.
            auto command = L"\"" + wt + L"\" new-tab --title \"NanaBox COM" +
                std::to_wstring(port) + L"\" -- \"" + systemDirectory +
                L"\\cmd.exe\" /d /v:off /c start /b /wait \"NanaBox Serial\" \"" +
                exe + L"\" --serial-terminal \"" + api + L"\"";
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION child{};
            winrt::check_bool(CreateProcessW(wt.c_str(), command.data(), nullptr, nullptr,
                FALSE, 0, nullptr, nullptr, &startup, &child));
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
        }

    private:
        std::wstring currentPipe_;
    };

    inline int RunSerialTerminal(std::wstring const& apiPath)
    {
        if (!IsSerialBrokerPath(apiPath)) return ERROR_INVALID_PARAMETER;

        struct Console
        {
            bool attached = false;
            winrt::handle input, output;
            DWORD inputMode{}, outputMode{};
            UINT inputCP{}, outputCP{};
            ~Console()
            {
                if (inputCP) SetConsoleCP(inputCP);
                if (outputCP) SetConsoleOutputCP(outputCP);
                if (inputCP && outputCP)
                {
                    SetConsoleMode(input.get(), inputMode);
                    SetConsoleMode(output.get(), outputMode);
                }
                if (attached) FreeConsole();
            }
        } console;
        if (AttachConsole(ATTACH_PARENT_PROCESS)) console.attached = true;
        else if (GetLastError() != ERROR_ACCESS_DENIED)
        {
            if (!AllocConsole()) return GetLastError();
            console.attached = true;
        }
        auto openConsole = [](PCWSTR name)
        {
            return CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ |
                FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        };
        console.input.attach(openConsole(L"CONIN$"));
        console.output.attach(openConsole(L"CONOUT$"));
        HANDLE in = console.input.get(), out = console.output.get();
        if (!GetConsoleMode(in, &console.inputMode) ||
            !GetConsoleMode(out, &console.outputMode)) return GetLastError();
        console.inputCP = GetConsoleCP();
        console.outputCP = GetConsoleOutputCP();
        if (!console.inputCP || !console.outputCP || !SetConsoleCP(CP_UTF8) ||
            !SetConsoleOutputCP(CP_UTF8) ||
            !SetConsoleMode(in, ENABLE_EXTENDED_FLAGS | ENABLE_VIRTUAL_TERMINAL_INPUT) ||
            !SetConsoleMode(out, console.outputMode | ENABLE_PROCESSED_OUTPUT |
                ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return GetLastError();

        auto display = [out](std::string_view bytes)
        {
            while (!bytes.empty())
            {
                DWORD written{};
                if (!WriteFile(out, bytes.data(), static_cast<DWORD>(bytes.size()),
                    &written, nullptr) || !written) return false;
                bytes.remove_prefix(written);
            }
            return true;
        };
        display("HCSBox Serial - Ctrl+] to detach\r\nAPI: ");
        display(winrt::to_string(apiPath));
        display("\r\n");
        auto connect = [](winrt::handle& target, std::wstring const& path, DWORD access)
        {
            for (int i = 0; ; ++i)
            {
                HANDLE h = CreateFileW(path.c_str(), access, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
                if (h != INVALID_HANDLE_VALUE)
                {
                    target.attach(h);
                    return DWORD{ ERROR_SUCCESS };
                }
                DWORD error = GetLastError();
                if (i == 49 || (error != ERROR_PIPE_BUSY && error != ERROR_FILE_NOT_FOUND))
                    return error;
                Sleep(100);
            }
        };
        winrt::handle pipe, status;
        constexpr DWORD readAccess = FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
        constexpr DWORD writeAccess = FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES;
        DWORD error = connect(pipe, apiPath, readAccess | writeAccess);
        if (!error) error = connect(status, apiPath + L".status", readAccess);
        if (error)
        {
            if (error == ERROR_ACCESS_DENIED)
                display("Access denied by the NanaBox serial broker. Use an authorized local account; "
                    "for a managed VM, ask its administrator to authorize desktop serial access.\r\n");
            else display("Cannot connect to the NanaBox serial broker.\r\n");
            return error;
        }

        struct Transfer
        {
            HANDLE file;
            winrt::handle event{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
            OVERLAPPED io{};
            bool pending = false;

            explicit Transfer(HANDLE h) : file(h) {}
            OVERLAPPED* Begin()
            {
                ResetEvent(event.get());
                io = {};
                io.hEvent = event.get();
                pending = true;
                return &io;
            }
            bool Submitted(BOOL result)
            {
                if (result) SetEvent(event.get());
                else if (GetLastError() != ERROR_IO_PENDING) pending = false;
                return pending;
            }
            bool Finish(DWORD& count)
            {
                pending = false;
                return GetOverlappedResult(file, &io, &count, TRUE) && count;
            }
            ~Transfer() { Cancel(); }
            void Cancel()
            {
                if (!pending) return;
                CancelIoEx(file, &io);
                DWORD ignored;
                Finish(ignored);
            }
        };

        char buffer[8192], states[128];
        bool connected = false;
        std::string sending, queued, line;
        wchar_t high = 0;
        Transfer reader(pipe.get()), writer(pipe.get()), monitor(status.get());
        if (!reader.event || !writer.event || !monitor.event) return ERROR_NOT_ENOUGH_MEMORY;
        for (;;)
        {
            if (!monitor.pending && !monitor.Submitted(ReadFile(status.get(), states,
                sizeof(states), nullptr, monitor.Begin()))) break;
            if (!reader.pending && !reader.Submitted(ReadFile(pipe.get(), buffer,
                sizeof(buffer), nullptr, reader.Begin()))) break;
            if (!writer.pending)
            {
                if (sending.empty()) sending.swap(queued);
                if (!sending.empty() && !writer.Submitted(WriteFile(pipe.get(), sending.data(),
                    static_cast<DWORD>(sending.size()), nullptr, writer.Begin()))) break;
            }

            HANDLE handles[] = { in, reader.event.get(), monitor.event.get(), writer.event.get() };
            if (WaitForMultipleObjects(writer.pending ? 4 : 3, handles, FALSE, INFINITE)
                == WAIT_FAILED) return GetLastError();
            DWORD count{};
            if (WaitForSingleObject(reader.event.get(), 0) == WAIT_OBJECT_0 &&
                (!reader.Finish(count) || !display({ buffer, count }))) break;
            if (WaitForSingleObject(monitor.event.get(), 0) == WAIT_OBJECT_0)
            {
                if (!monitor.Finish(count)) break;
                for (DWORD i = 0; i < count; ++i)
                {
                    if (states[i] != '\n')
                    {
                        if (line.size() >= 32) return ERROR_INVALID_DATA;
                        line += states[i];
                        continue;
                    }
                    // No pending keystrokes may cross a guest power cycle.
                    writer.Cancel();
                    sending.clear();
                    queued.clear();
                    high = 0;
                    connected = line == "connected";
                    if (connected)
                    {
                        if (!FlushConsoleInputBuffer(in)) return GetLastError();
                        display("\r\n[Serial] Connected.\r\n");
                    }
                    else if (line == "paused")
                        display("\r\n[Serial] VM stopped. Waiting for power on.\r\n");
                    else if (line == "busy")
                        display("\r\n[Serial] Upstream pipe is busy. Waiting for its current client.\r\n");
                    else if (line == "missing")
                        display("\r\n[Serial] Upstream pipe is missing. Waiting for the guest.\r\n");
                    else if (line == "denied")
                        display("\r\n[Serial] Access to the upstream pipe was denied.\r\n");
                    else if (line == "waiting")
                        display("\r\n[Serial] Waiting for the serial port.\r\n");
                    else return ERROR_INVALID_DATA;
                    line.clear();
                }
            }
            if (writer.pending && WaitForSingleObject(writer.event.get(), 0) == WAIT_OBJECT_0)
            {
                if (!writer.Finish(count)) break;
                sending.erase(0, count);
            }
            if (WaitForSingleObject(in, 0) != WAIT_OBJECT_0) continue;
            INPUT_RECORD records[128];
            if (!ReadConsoleInputW(in, records, 128, &count)) return GetLastError();
            for (DWORD i = 0; i < count; ++i)
            {
                auto const& key = records[i].Event.KeyEvent;
                if (records[i].EventType != KEY_EVENT || !key.bKeyDown) continue;
                wchar_t c = key.uChar.UnicodeChar;
                if (c == 0x1d) return 0;
                if (!connected || !c) continue;
                if (IS_HIGH_SURROGATE(c)) { high = c; continue; }
                wchar_t pair[] = { high, c };
                char utf8[8];
                int length = WideCharToMultiByte(CP_UTF8, 0, high ? pair : pair + 1,
                    high ? 2 : 1, utf8, sizeof(utf8), nullptr, nullptr);
                high = 0;
                if (!length) return GetLastError();
                if (queued.size() + length * key.wRepeatCount > 256 * 1024)
                {
                    display("\r\nSerial input queue full. Detaching.\r\n");
                    return ERROR_BUFFER_OVERFLOW;
                }
                for (WORD n = 0; n < key.wRepeatCount; ++n) queued.append(utf8, length);
            }
        }
        return 0;
    }
}
