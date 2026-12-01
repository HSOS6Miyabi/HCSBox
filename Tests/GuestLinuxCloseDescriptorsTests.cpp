#include "../GuestTool/GuestLinuxCloseDescriptors.h"
#ifndef _WIN32
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <initializer_list>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace NanaBox::GuestLinux::CloseDescriptors;

namespace
{
struct Fixture
{
    std::vector<int> Open{3, 4, 8, 15, 200};
    std::vector<std::pair<unsigned, unsigned>> Ranges;
    std::vector<std::string> Entries;
    std::size_t EntryIndex = 0;
    bool ListedOpenDescriptors = false;
    int Directory = 250;
    bool DirectoryFailure = false;
    bool CloseDirectoryFailure = false;
    std::size_t EnosysAtRange = 1;
};
Fixture *current;

struct MockOps
{
    static long CloseRange(unsigned first, unsigned last) noexcept
    {
        auto &f = *current;
        f.Ranges.emplace_back(first, last);
        if (f.Ranges.size() == f.EnosysAtRange)
        {
            errno = ENOSYS;
            return -1;
        }
        for (auto i = f.Open.begin(); i != f.Open.end();)
            if (static_cast<unsigned>(*i) >= first && static_cast<unsigned>(*i) <= last)
                i = f.Open.erase(i);
            else
                ++i;
        return 0;
    }
    static int OpenDirectory() noexcept
    {
        if (current->DirectoryFailure)
        {
            errno = EACCES;
            return -1;
        }
        current->Open.push_back(current->Directory);
        return current->Directory;
    }
    static long ReadDirectory(int, void *buffer, std::size_t size) noexcept
    {
        auto &f = *current;
        if (f.EntryIndex < f.Entries.size())
        {
            auto const &record = f.Entries[f.EntryIndex++];
            if (record.size() > size)
            {
                errno = EIO;
                return -1;
            }
            std::memcpy(buffer, record.data(), record.size());
            return static_cast<long>(record.size());
        }
        if (f.ListedOpenDescriptors)
            return 0;
        f.ListedOpenDescriptors = true;
        std::size_t used = 0;
        for (int fd : f.Open)
        {
            auto name = std::to_string(fd);
            auto length = offsetof(DirectoryEntry, Name) + name.size() + 1;
            if (length > size - used)
                break;
            auto *entry = static_cast<unsigned char *>(buffer) + used;
            std::memset(entry, 0, length);
            auto recordLength = static_cast<unsigned short>(length);
            std::memcpy(entry + offsetof(DirectoryEntry, Length), &recordLength, sizeof(recordLength));
            std::memcpy(entry + offsetof(DirectoryEntry, Name), name.c_str(), name.size() + 1);
            used += length;
        }
        return static_cast<long>(used);
    }
    static int Close(int fd) noexcept
    {
        if (fd == current->Directory && current->CloseDirectoryFailure)
        {
            errno = EINTR;
            return -1;
        }
        auto i = std::find(current->Open.begin(), current->Open.end(), fd);
        if (i == current->Open.end())
        {
            errno = EBADF;
            return -1;
        }
        current->Open.erase(i);
        return 0;
    }
};

struct ForceEnosysOps : SystemCalls
{
    static long CloseRange(unsigned, unsigned) noexcept
    {
        errno = ENOSYS;
        return -1;
    }
};

void Require(bool value, char const *message)
{
    if (!value)
    {
        std::fprintf(stderr, "FAIL: %s (errno=%d)\n", message, errno);
        std::exit(1);
    }
}

std::string Dirent(std::string const &name, unsigned short lengthOverride = 0)
{
    auto length = offsetof(DirectoryEntry, Name) + name.size() + 1;
    std::string result(length, '\0');
    auto reclen = lengthOverride ? lengthOverride : static_cast<unsigned short>(length);
    std::memcpy(result.data() + offsetof(DirectoryEntry, Length), &reclen, sizeof(reclen));
    std::memcpy(result.data() + offsetof(DirectoryEntry, Name), name.data(), name.size());
    if (!name.empty() && name.back() != '!')
        result.back() = '\0';
    return result;
}

void TestFallbackAndKeepSet()
{
    Fixture fixture;
    current = &fixture;
    int keep[]{4, 15};
    Require(CloseExceptWith<MockOps>(keep, 2), "ENOSYS fallback should close non-kept descriptors");
    Require(fixture.Ranges.size() == 1 && fixture.Ranges[0] == std::make_pair(0u, 3u),
            "fallback should begin after the first range reports ENOSYS");
    Require(fixture.Open == std::vector<int>({4, 15}), "keep descriptors must survive and every other FD must close");
    std::puts("ok - ENOSYS fallback preserves keep set and closes descriptors above a simulated limit");
}

void TestPartialRangeEnosys()
{
    Fixture fixture;
    fixture.Open.push_back(50000); // Models an inherited FD above a lowered RLIMIT_NOFILE.
    fixture.EnosysAtRange = 2;
    current = &fixture;
    int keep[]{4, 15};
    Require(CloseExceptWith<MockOps>(keep, 2), "partial close_range followed by ENOSYS must enumerate the remainder");
    Require(fixture.Ranges.size() == 2 && fixture.Ranges[0] == std::make_pair(0u, 3u) &&
                fixture.Ranges[1] == std::make_pair(5u, 14u),
            "partial close_range calls must stop exactly at the ENOSYS range");
    Require(fixture.Open == std::vector<int>({4, 15}), "fallback must close residual low and high descriptors");
    std::puts("ok - partial close_range ENOSYS fallback closes residual descriptors");
}

void TestRejectedDirectoryAndCancellationFailures()
{
    int keep[]{4, 15};
    Fixture missing;
    missing.DirectoryFailure = true;
    current = &missing;
    errno = 0;
    Require(!CloseExceptWith<MockOps>(keep, 2) && errno == EACCES, "missing /proc descriptor inventory must fail closed");

    Fixture cancelled;
    cancelled.CloseDirectoryFailure = true;
    current = &cancelled;
    errno = 0;
    Require(!CloseExceptWith<MockOps>(keep, 2) && errno == EINTR,
            "directory close cancellation/error must be returned, not hidden");
    std::puts("ok - missing proc and cancellation close errors fail closed");
}

void TestMaliciousDirectoryRecords()
{
    int keep[]{4, 15};
    for (auto malformed : {Dirent("8", 1), Dirent("8x"), Dirent("8!")})
    {
        Fixture fixture;
        fixture.Entries.push_back(std::move(malformed));
        current = &fixture;
        errno = 0;
        Require(!CloseExceptWith<MockOps>(keep, 2) && errno == EIO,
                "malformed getdents64 data must be rejected with EIO");
    }
    std::puts("ok - malicious getdents64 lengths, names and termination fail closed");
}

void TestForkRealDescriptorsAboveRlimit()
{
    int kept[2]{-1, -1}, report[2]{-1, -1};
    Require(::pipe(kept) == 0 && ::pipe(report) == 0, "create isolated test pipes");
    int highA = ::fcntl(report[1], F_DUPFD_CLOEXEC, 400);
    int highB = ::fcntl(report[1], F_DUPFD_CLOEXEC, 500);
    Require(highA >= 400 && highB >= 500, "create inherited descriptors above the future rlimit");
    auto child = ::fork();
    Require(child >= 0, "fork isolated descriptor child");
    if (!child)
    {
        ::close(kept[1]);
        ::close(report[0]);
        rlimit limit{64, 64};
        if (::setrlimit(RLIMIT_NOFILE, &limit))
            _exit(20);
        int preserve[]{kept[0], report[1]};
        std::sort(std::begin(preserve), std::end(preserve));
        bool ok = CloseExceptWith<ForceEnosysOps>(preserve, 2);
        char result = ok && ::fcntl(kept[0], F_GETFD) >= 0 && ::fcntl(report[1], F_GETFD) >= 0 &&
                              ::fcntl(highA, F_GETFD) < 0 && errno == EBADF && ::fcntl(highB, F_GETFD) < 0 && errno == EBADF
                          ? 'P'
                          : 'F';
        (void)::write(report[1], &result, 1);
        _exit(result == 'P' ? 0 : 21);
    }
    ::close(kept[0]);
    ::close(kept[1]);
    ::close(report[1]);
    ::close(highA);
    ::close(highB);
    char result = 0;
    auto count = ::read(report[0], &result, 1);
    int status = 0;
    (void)::waitpid(child, &status, 0);
    ::close(report[0]);
    Require(count == 1 && result == 'P' && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "fallback should preserve only keep FDs and close inherited FDs above RLIMIT_NOFILE");
    std::puts("ok - real fork fallback closes inherited FDs above lowered RLIMIT_NOFILE");
}
}

int main()
{
    TestFallbackAndKeepSet();
    TestPartialRangeEnosys();
    TestRejectedDirectoryAndCancellationFailures();
    TestMaliciousDirectoryRecords();
    TestForkRealDescriptorsAboveRlimit();
    std::puts("PASS: Guest Linux close-descriptor isolation tests (no filesystem freeze path)");
}
#endif
