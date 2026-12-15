#include "../NanaBox/NativeColdStartAdmission.h"
#include <cassert>
#include <stdexcept>
#include <vector>

namespace
{
    constexpr int notFound = -7, accessDenied = -5, success = 0;
    struct State
    {
        std::vector<int> order;
        int locks = 0;
        int status = notFound;
        bool competing = false, handle = false;
    };
    struct Lock
    {
        State& state;
        explicit Lock(State& s) : state(s)
        {
            if (state.competing) throw std::runtime_error("owned");
            ++state.locks;
            state.order.push_back(1);
        }
        ~Lock() { --state.locks; state.order.push_back(4); }
    };
    struct Proof
    {
        Lock lock;
        explicit Proof(State* const& state) : lock(*state) { VerifyAbsent(); }
        void VerifyAbsent() const
        {
            assert(lock.state.locks == 1);
            lock.state.order.push_back(2);
            if (!NanaBox::NativeColdStartAbsent(lock.state.status, notFound, lock.state.handle))
                throw std::runtime_error("unproved absence");
        }
    };
}

int main()
{
    using namespace NanaBox;
    static_assert(noexcept(NativeColdStartAbsent(notFound, notFound, false)));
    assert(NativeColdStartAbsent(notFound, notFound, false));
    assert(!NativeColdStartAbsent(notFound, notFound, true));
    assert(!NativeColdStartAbsent(success, notFound, false));
    assert(!NativeColdStartAbsent(success, notFound, true));
    assert(!NativeColdStartAbsent(accessDenied, notFound, false));
    for (auto scenario : {0, 1, 2, 3, 4, 5, 6, 7})
    {
        State state;
        state.competing = scenario == 1;
        state.handle = scenario == 2;
        state.status = scenario == 3 ? accessDenied : notFound;
        bool inspected = false, authorized = false;
        try
        {
            auto proof = PinColdStartAdmission<Proof>(&state,
                [&]()
                {
                    assert(state.locks == 1);
                    assert((state.order == std::vector<int>{1, 2}));
                    state.order.push_back(3); inspected = true;
                    if (scenario == 5) state.handle = true;
                    if (scenario == 6) state.status = accessDenied;
                    if (scenario == 7) throw std::runtime_error("inspection refused");
                },
                [&]()
                {
                    assert(state.locks == 1);
                    assert((state.order == std::vector<int>{1, 2, 3, 2}));
                    state.order.push_back(5); authorized = true;
                    if (scenario == 4) throw std::runtime_error("authorization refused");
                });
            assert(scenario == 0);
            assert(state.locks == 1 && authorized);
            // Production handoff uses the same mutex on the owner thread.
            Lock own(state);
            proof.reset();
            assert(state.locks == 1);
        }
        catch (std::runtime_error const&)
        {
            assert(scenario != 0);
        }
        assert(state.locks == 0);
        assert(inspected == (scenario == 0 || scenario >= 4));
        assert(authorized == (scenario == 0 || scenario == 4));
        if (scenario == 4) assert((state.order == std::vector<int>{1, 2, 3, 2, 5, 4}));
        if (scenario == 5 || scenario == 6) assert((state.order == std::vector<int>{1, 2, 3, 2, 4}));
        if (scenario == 7) assert((state.order == std::vector<int>{1, 2, 3, 4}));
        if (scenario == 2 || scenario == 3) assert((state.order == std::vector<int>{1, 2, 4}));
        if (scenario == 1) assert(state.order.empty());
    }
}
