#define wmain NativePlan9FrontendEntry
#include "../GuestTool/WinFspPlan9.cpp"
#undef wmain

#include <array>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void CheckStatus(NTSTATUS status, char const* operation)
    {
        if (status < 0) throw std::runtime_error(std::string(operation) + " failed with NTSTATUS " + std::to_string(static_cast<std::uint32_t>(status)));
    }

    PVOID OpenPath(FSP_FILE_SYSTEM_INTERFACE const& callbacks, FSP_FILE_SYSTEM* fs, PWSTR path, UINT32 access)
    {
        PVOID context = nullptr;
        FSP_FSCTL_FILE_INFO info{};
        CheckStatus(callbacks.Open(fs, path, FILE_NON_DIRECTORY_FILE, access, &context, &info), "Open callback");
        Check(context != nullptr, "Open callback returned an empty file context");
        return context;
    }

    std::string ReadAll(FSP_FILE_SYSTEM_INTERFACE const& callbacks, FSP_FILE_SYSTEM* fs, PVOID context)
    {
        std::array<char, 4096> buffer{};
        ULONG count = 0;
        CheckStatus(callbacks.Read(fs, context, buffer.data(), 0, static_cast<ULONG>(buffer.size()), &count), "Read callback");
        return std::string(buffer.data(), count);
    }

    void Close(FSP_FILE_SYSTEM_INTERFACE const& callbacks, FSP_FILE_SYSTEM* fs, PVOID context)
    {
        callbacks.Cleanup(fs, context, nullptr, 0);
        callbacks.Close(fs, context);
    }
}

int main(int argc, char** argv)
{
    try
    {
        Check(argc == 2, "usage: WinFspPlan9NativeAppendCallbacks.Tests.exe <temporary-loopback-port>");
        auto port = static_cast<unsigned>(std::stoul(argv[1]));
        Check(port > 0 && port <= 65535, "loopback port is outside the TCP range");

        Context context(port, true, false, L"", L"");
        context.P9.Connect("root", true);
        NativePlan9Filesystem native(context);
        FSP_FILE_SYSTEM fs{};
        fs.UserContext = &native;
        auto const& callbacks = native.CallbackTestInterface();

        auto appendOnly = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\append"), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES);
        ULONG count = 0;
        FSP_FSCTL_FILE_INFO info{};
        constexpr char x[] = "X";
        CheckStatus(callbacks.Write(&fs, appendOnly, const_cast<char*>(x), UINT64(-1), 1, TRUE, FALSE, &count, &info), "append-only EOF write");
        Check(count == 1, "append-only write returned a wrong byte count");
        count = 99;
        CheckStatus(callbacks.Write(&fs, appendOnly, const_cast<char*>(x), UINT64(-1), 1, TRUE, TRUE, &count, &info), "constrained append");
        Check(count == 0, "constrained append must write zero bytes");
        auto appendReader = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\append"), FILE_READ_DATA | FILE_READ_ATTRIBUTES);
        Check(ReadAll(callbacks, &fs, appendReader) == "baseX", "append-only or constrained write changed unexpected content");
        Close(callbacks, &fs, appendReader);
        Close(callbacks, &fs, appendOnly);

        auto source = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\source"), FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES);
        auto oldTarget = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\target"), FILE_READ_DATA | FILE_READ_ATTRIBUTES);
        CheckStatus(callbacks.Rename(&fs, nullptr, const_cast<PWSTR>(L"\\source"), const_cast<PWSTR>(L"\\target"), TRUE), "replace rename callback");
        constexpr char a[] = "A";
        count = 0;
        CheckStatus(callbacks.Write(&fs, source, const_cast<char*>(a), UINT64(-1), 1, TRUE, FALSE, &count, &info), "mixed EOF write after replace");
        Check(count == 1, "mixed EOF append returned a wrong byte count");
        Check(ReadAll(callbacks, &fs, source) == "sourceA", "mixed append did not remain on the opened source object");
        Check(ReadAll(callbacks, &fs, oldTarget) == "target", "stale target handle changed after replacement");
        auto movedTarget = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\target"), FILE_READ_DATA | FILE_READ_ATTRIBUTES);
        Check(ReadAll(callbacks, &fs, movedTarget) == "sourceA", "replacement path does not contain the moved source object");
        auto allocationStatus = callbacks.SetFileSize(&fs, source, 4096, TRUE, &info);
        Check(allocationStatus < 0, "allocation growth must fail without a reserve operation");
        Check(ReadAll(callbacks, &fs, source) == "sourceA", "rejected allocation growth changed the file");

        auto writerA = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\parallel"), FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES);
        auto writerB = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\parallel"), FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES);
        constexpr char prefix[] = "Z";
        count = 0;
        CheckStatus(callbacks.Write(&fs, writerA, const_cast<char*>(prefix), 0, 1, FALSE, FALSE, &count, &info), "positioned mixed write");
        Check(count == 1, "positioned write returned a wrong byte count");
        std::atomic<unsigned> failures{0};
        auto appendMany = [&](PVOID handle, char value)
        {
            for (unsigned i = 0; i < 100; ++i)
            {
                ULONG written = 0;
                auto status = callbacks.Write(&fs, handle, &value, UINT64(-1), 1, TRUE, FALSE, &written, &info);
                if (status < 0 || written != 1) ++failures;
            }
        };
        std::thread first(appendMany, writerA, 'A');
        std::thread second(appendMany, writerB, 'B');
        first.join();
        second.join();
        Check(failures.load() == 0, "concurrent mixed EOF callback write failed");
        auto parallelReader = OpenPath(callbacks, &fs, const_cast<PWSTR>(L"\\parallel"), FILE_READ_DATA | FILE_READ_ATTRIBUTES);
        auto parallel = ReadAll(callbacks, &fs, parallelReader);
        Check(parallel.size() == 201 && parallel[0] == 'Z', "parallel EOF appends lost bytes or changed the positioned prefix");
        unsigned aCount = 0, bCount = 0;
        for (char value : parallel) { if (value == 'A') ++aCount; if (value == 'B') ++bCount; }
        Check(aCount == 100 && bCount == 100, "parallel append payload counts differ");

        Close(callbacks, &fs, parallelReader);
        Close(callbacks, &fs, writerB);
        Close(callbacks, &fs, writerA);
        Close(callbacks, &fs, movedTarget);
        Close(callbacks, &fs, oldTarget);
        Close(callbacks, &fs, source);
        std::cout << "Native append callbacks passed against temporary loopback Go 9P.\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
