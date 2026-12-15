// Portable: c++ -std=c++17 -Wall -Wextra -Werror Tests/SerialPipePair.Tests.cpp -o test
#include "../NanaBox/SerialPipePair.h"
#include <cassert>

using namespace NanaBox::SerialPipePair;
static_assert(WaitMilliseconds(0,5000,100) == 100);
static_assert(WaitMilliseconds(4951,5000,100) == 49);
static_assert(WaitMilliseconds(5000,5000,100) == 0);
static_assert(WaitMilliseconds(5001,5000,100) == 0);

struct Handle
{
    unsigned* active = nullptr;
    std::uint32_t pid = 0;
    Handle() = default;
    Handle(Handle const&) = delete;
    ~Handle() { if (active) --*active; }
    void Open(unsigned& count, std::uint32_t process)
    { assert(!active); active = &count; pid = process; ++count; }
    Handle& operator=(Handle&& other) noexcept
    {
        assert(!active);
        active = other.active; pid = other.pid;
        other.active = nullptr;
        return *this;
    }
};

int main()
{
    unsigned active = 0;
    {
        Handle data,status;
        std::uint32_t statusPid = 90, statusError = 11, queryError = 0, dataError = 0;
        auto open = [&](bool isStatus, Handle& target) -> std::uint32_t
        {
            auto error = isStatus ? statusError : dataError;
            if (error) return error;
            target.Open(active, isStatus ? statusPid : 90);
            return 0;
        };
        auto owner = [&](Handle const& handle, std::uint32_t& pid) -> std::uint32_t
        {
            pid = handle.pid;
            return queryError;
        };
        for (int attempt = 0; attempt != 20; ++attempt)
        {
            auto busy = AttachOnce(data,status,open,owner);
            assert(!busy.Connected() && busy.Error == 11 && !busy.DifferentOwners);
            assert(!data.active && !status.active && !active); // no data slot held between retries
        }
        statusError = 0; statusPid = 91;
        auto replaced = AttachOnce(data,status,open,owner);
        assert(!replaced.Connected() && replaced.DifferentOwners && !active);
        dataError = 21;
        auto absent = AttachOnce(data,status,open,owner);
        assert(!absent.Connected() && absent.Error == 21 && !active);
        dataError = 0; statusPid = 90; queryError = 42;
        auto unknown = AttachOnce(data,status,open,owner);
        assert(!unknown.Connected() && unknown.Error == 42 && !active);
        queryError = 0;
        auto connected = AttachOnce(data,status,open,owner);
        assert(connected.Connected() && data.pid == 90 && status.pid == 90 && active == 2);
    }
    assert(!active);
}
