// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "SerialConsoleBroker.h"
#include "SerialPipePair.h"
#include "SerialConsoleStatusOrder.h"
#include "SerialConsoleInput.h"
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

        void Open(std::wstring const& pipe, unsigned port, bool suspended)
        {
            if (port != 1 && port != 2) throw winrt::hresult_invalid_argument();
            bool const start = broker_.ApiPath().empty() || pipe != currentPipe_;
            try
            {
                broker_.Pause(suspended);
                if (start)
                {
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
        winrt::handle pipe, status;
        auto statusPath = apiPath + L".status";
        auto open = [&](bool isStatus, winrt::handle& handle) -> std::uint32_t
        {
            constexpr DWORD readAccess = FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
            constexpr DWORD writeAccess = FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES;
            HANDLE next = CreateFileW((isStatus ? statusPath : apiPath).c_str(),
                readAccess | (isStatus ? 0 : writeAccess), 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (next == INVALID_HANDLE_VALUE) return GetLastError();
            handle.attach(next);
            return ERROR_SUCCESS;
        };
        auto owner = [](winrt::handle const& handle, std::uint32_t& process) -> std::uint32_t
        {
            ULONG id = 0;
            if (!GetNamedPipeServerProcessId(handle.get(), &id)) return GetLastError();
            process = static_cast<std::uint32_t>(id);
            return ERROR_SUCCESS;
        };
        const auto deadline = GetTickCount64() + 5000;
        DWORD last = ERROR_SUCCESS;
        for (;;)
        {
            auto acquired = SerialPipePair::AttachOnce(pipe, status, open, owner);
            if (acquired.Connected()) break;
            if (acquired.DifferentOwners)
            {
                display("The relay changed while opening. Reopen this terminal from HCSBox.\r\n");
                return ERROR_REVISION_MISMATCH;
            }
            DWORD error = acquired.Error;
            if (error == ERROR_ACCESS_DENIED)
            {
                display("Access denied by the NanaBox serial broker. Use an authorized local account; "
                    "for a managed VM, ask its administrator to authorize desktop serial access.\r\n");
                return error;
            }
            if (error != ERROR_PIPE_BUSY && error != ERROR_FILE_NOT_FOUND &&
                error != ERROR_BROKEN_PIPE && error != ERROR_PIPE_NOT_CONNECTED && error != ERROR_NO_DATA)
            {
                display("Cannot open the NanaBox serial relay. Reopen this terminal from HCSBox.\r\n");
                return error;
            }
            auto now = GetTickCount64();
            auto wait = SerialPipePair::WaitMilliseconds(now, deadline, 100);
            if (!wait)
            {
                display(error == ERROR_PIPE_BUSY ?
                    "Serial relay slots are busy. Close an unused serial terminal and reopen this one.\r\n" :
                    "Serial relay unavailable. Check that the VM is running, then reopen this terminal.\r\n");
                return error;
            }
            if (error != last)
                display(error == ERROR_PIPE_BUSY ?
                    "Serial relay slots are busy. Waiting briefly; Ctrl+] cancels.\r\n" :
                    "Waiting briefly for the serial relay; Ctrl+] cancels.\r\n");
            last = error;
            const auto nextAttempt = now + wait;
            while (auto remaining = SerialPipePair::WaitMilliseconds(GetTickCount64(), nextAttempt, 100))
            {
                auto ready = WaitForSingleObject(in, remaining);
                if (ready == WAIT_TIMEOUT) break;
                if (ready == WAIT_FAILED) return GetLastError();
                INPUT_RECORD records[32];
                DWORD count = 0;
                if (!ReadConsoleInputW(in, records, 32, &count)) return GetLastError();
                for (DWORD i = 0; i < count; ++i)
                    if (records[i].EventType == KEY_EVENT && records[i].Event.KeyEvent.bKeyDown &&
                        records[i].Event.KeyEvent.uChar.UnicodeChar == 0x1d) return 0;
                // All other input before attachment is discarded.
            }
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
        SerialConsoleStatusOrder::Status statusOrder;
        std::string sending, queued;
        SerialConsoleInput consoleInput;
        Transfer reader(pipe.get()), writer(pipe.get()), monitor(status.get());
        if (!reader.event || !writer.event || !monitor.event) return ERROR_NOT_ENOUGH_MEMORY;
        for (;;)
        {
            if (!monitor.pending && !monitor.Submitted(ReadFile(status.get(), states,
                sizeof(states), nullptr, monitor.Begin()))) break;
            if (!reader.pending && !reader.Submitted(ReadFile(pipe.get(), buffer,
                sizeof(buffer), nullptr, reader.Begin()))) break;
            HANDLE handles[] = { in, reader.event.get(), monitor.event.get(), writer.event.get() };
            DWORD const wait = statusOrder.CanSend(false) && !writer.pending &&
                (!sending.empty() || !queued.empty()) ? 0 : INFINITE;
            if (WaitForMultipleObjects(writer.pending ? 4 : 3, handles, FALSE, wait)
                == WAIT_FAILED) return GetLastError();
            DWORD count{};
            if (WaitForSingleObject(reader.event.get(), 0) == WAIT_OBJECT_0 &&
                (!reader.Finish(count) || !display({ buffer, count }))) break;
            if (WaitForSingleObject(monitor.event.get(), 0) == WAIT_OBJECT_0)
            {
                if (!monitor.Finish(count)) break;
                // Even a partial record suspends writes. Process the ready
                // status before submitting another chunk of queued input.
                auto result = statusOrder.Feed({ states, count }, [&]
                {
                    writer.Cancel();
                    sending.clear();
                    queued.clear();
                    consoleInput.Reset();
                }, [&](std::string_view line) -> DWORD
                {
                    if (line == "connected")
                    {
                        if (!FlushConsoleInputBuffer(in)) return GetLastError();
                        display("\r\n[Serial] Connected.\r\n");
                    }
                    else if (line == "paused")
                        display("\r\n[Serial] Serial input is suspended. Resume or start the VM to continue.\r\n");
                    else if (line == "busy")
                        display("\r\n[Serial] Upstream pipe is busy. Waiting for its current client.\r\n");
                    else if (line == "missing")
                        display("\r\n[Serial] Upstream pipe is missing. Waiting for the guest.\r\n");
                    else if (line == "denied")
                        display("\r\n[Serial] Access to the upstream pipe was denied.\r\n");
                    else
                        display("\r\n[Serial] Waiting for the serial port.\r\n");
                    return ERROR_SUCCESS;
                }, static_cast<DWORD>(ERROR_INVALID_DATA));
                if (result != ERROR_SUCCESS) return result;
                // Re-arm before considering writes, so an immediately ready
                // next status record wins on the next pass.
                continue;
            }
            if (writer.pending && WaitForSingleObject(writer.event.get(), 0) == WAIT_OBJECT_0)
            {
                if (!writer.Finish(count)) break;
                sending.erase(0, count);
            }
            if (WaitForSingleObject(in, 0) == WAIT_OBJECT_0)
            {
                INPUT_RECORD records[128];
                if (!ReadConsoleInputW(in, records, 128, &count)) return GetLastError();
                auto result = VisitSerialInputBatch(records, count, [](INPUT_RECORD const& record)
                {
                    return record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown &&
                        record.Event.KeyEvent.uChar.UnicodeChar == 0x1d;
                }, [&](INPUT_RECORD const& record)
                {
                    if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown ||
                        !statusOrder.CanSend(false)) return true;
                    auto const& key = record.Event.KeyEvent;
                    auto c = key.uChar.UnicodeChar;
                    bool accepted=true;
                    if(c) accepted=consoleInput.Append(static_cast<char16_t>(c),key.wRepeatCount,queued,256*1024);
                    else if (!(key.dwControlKeyState & (SHIFT_PRESSED|LEFT_CTRL_PRESSED|RIGHT_CTRL_PRESSED|
                        LEFT_ALT_PRESSED|RIGHT_ALT_PRESSED)))
                    {
                        // Ordinary cursor mode only; do not invent modifier or keypad sequences.
                        using Nav=SerialConsoleInput::Navigation;
                        auto append=[&](Nav nav){return consoleInput.AppendNavigation(nav,key.wRepeatCount,queued,256*1024);};
                        switch(key.wVirtualKeyCode)
                        {
                        case VK_UP: accepted=append(Nav::Up); break;
                        case VK_DOWN: accepted=append(Nav::Down); break;
                        case VK_RIGHT: accepted=append(Nav::Right); break;
                        case VK_LEFT: accepted=append(Nav::Left); break;
                        case VK_HOME: accepted=append(Nav::Home); break;
                        case VK_END: accepted=append(Nav::End); break;
                        case VK_INSERT: accepted=append(Nav::Insert); break;
                        case VK_DELETE: accepted=append(Nav::Delete); break;
                        case VK_PRIOR: accepted=append(Nav::PageUp); break;
                        case VK_NEXT: accepted=append(Nav::PageDown); break;
                        }
                    }
                    return accepted;
                });
                if (result == SerialInputBatchResult::Detach) return 0;
                if (result == SerialInputBatchResult::Rejected)
                {
                    display("\r\nSerial input queue full. Detaching.\r\n");
                    return ERROR_BUFFER_OVERFLOW;
                }
            }

            // Poll the console first when both input and the next write are
            // ready. Ctrl+] must not submit already queued bytes on its way out.
            if (!writer.pending && statusOrder.CanSend(WaitForSingleObject(monitor.event.get(), 0) == WAIT_OBJECT_0))
            {
                if (sending.empty()) sending.swap(queued);
                if (!sending.empty() && !writer.Submitted(WriteFile(pipe.get(), sending.data(),
                    static_cast<DWORD>(sending.size()), nullptr, writer.Begin()))) break;
            }
        }
        display("\r\n[Serial] Relay disconnected. Reopen the terminal from HCSBox; unsent input was discarded.\r\n");
        return ERROR_BROKEN_PIPE;
    }
}
