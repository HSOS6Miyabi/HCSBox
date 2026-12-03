// Test-only dispatch of real WinFsp Native callbacks. No volume or UNC mount.
#define wmain NanaBoxEmbeddedDecoderWmain
#include "../GuestTool/WinFspPlan9.cpp"
#undef wmain
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc != 2) throw std::runtime_error("usage: WinFspPlan9NativeReadOnlyCallbacks <loopback-port>");
        auto port = std::stoul(argv[1]);
        if (!port || port > 65535) throw std::runtime_error("invalid loopback port");

        (void)LoadWinFsp();
        Context state(static_cast<unsigned>(port), true, true, L"", L"");
        state.P9.Connect("TestShare", true);
        NativePlan9Filesystem native(state);
        FSP_FILE_SYSTEM system{};
        system.UserContext = &native;
        auto const& callbacks = native.CallbackTestInterface();

        wchar_t path[] = L"\\hello.txt";
        PVOID file = nullptr;
        FSP_FSCTL_FILE_INFO info{};
        auto openStatus = callbacks.Open(&system, path, FILE_NON_DIRECTORY_FILE,
            FILE_READ_DATA | FILE_READ_ATTRIBUTES, &file, &info);
        auto writeProtect = FspNtStatusFromWin32(ERROR_WRITE_PROTECT);
        if (openStatus != 0)
        {
            std::cerr << "open callback status=0x" << std::hex << static_cast<unsigned long>(openStatus) << "\n";
            throw std::runtime_error("open readonly callback fixture file failed");
        }

        auto expectWriteProtected = [&](NTSTATUS status, char const* operation)
        {
            if (status != writeProtect)
                throw std::runtime_error(std::string(operation) + " did not return write-protected status");
        };

        expectWriteProtected(callbacks.SetFileSize(&system, file, 0, FALSE, &info), "truncate callback");
        expectWriteProtected(callbacks.SetBasicInfo(&system, file, FILE_ATTRIBUTE_READONLY, 0,
            0, 0, 0, &info), "basic attributes callback");
        expectWriteProtected(callbacks.SetBasicInfo(&system, file, INVALID_FILE_ATTRIBUTES, 0,
            132537600000000000ULL, 132537600000000000ULL, 0, &info), "basic times callback");
        expectWriteProtected(callbacks.Overwrite(&system, file, FILE_ATTRIBUTE_NORMAL, TRUE, 0, &info),
            "overwrite callback");

        callbacks.Close(&system, file);
        std::cout << "PASS readonly Native callbacks: truncate, attributes, times and overwrite denied\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
