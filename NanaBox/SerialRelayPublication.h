// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <atomic>

namespace NanaBox
{
    // One owner serializes launches and joins the previous worker before a
    // replacement. Only Available() and the worker lease cross threads.
    class SerialRelayPublication
    {
        std::atomic<bool> Active{false};

        struct Lease
        {
            SerialRelayPublication& Owner;
            ~Lease(){Owner.Active.store(false);}
        };

    public:
        bool Available() const noexcept {return Active.load();}

        template<class Spawn>
        void Launch(Spawn spawn)
        {
            // Publish before spawning: a worker that exits before spawn
            // returns must be able to revoke publication, not be overwritten.
            Active.store(true);
            try {spawn();}
            catch(...){Active.store(false);throw;}
        }

        template<class Work>
        void Run(Work work)
        {
            Lease lease{*this};
            work();
        }
    };
}
