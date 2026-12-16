// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/SerialRelayPublication.h"
#include <cassert>
#include <future>
#include <stdexcept>
#include <thread>

int main()
{
    NanaBox::SerialRelayPublication publication;
    assert(!publication.Available());

    // An immediate normal exit can precede the spawn callback's return.
    publication.Launch([&]
    {
        std::thread worker([&]{publication.Run([&]{assert(publication.Available());});});
        worker.join();
        assert(!publication.Available());
    });
    assert(!publication.Available());

    // A live worker publishes while its native handles would be owned, then
    // the exceptional exit retracts the address for the owner's retry loop.
    std::promise<void> entered,finish;
    auto enteredSignal=entered.get_future(),finishSignal=finish.get_future();
    std::thread worker;
    bool failed=false;
    publication.Launch([&]
    {
        worker=std::thread([&]
        {
            try
            {
                publication.Run([&]
                {
                    entered.set_value();
                    finishSignal.get();
                    throw std::runtime_error("worker failed");
                });
            }
            catch(std::runtime_error const&){failed=true;}
        });
    });
    enteredSignal.get();
    assert(publication.Available());
    finish.set_value();
    worker.join();
    assert(failed&&!publication.Available());

    bool couldNotSpawn=false;
    try {publication.Launch([]{throw std::runtime_error("could not start worker");});}
    catch(std::runtime_error const&){couldNotSpawn=true;}
    assert(couldNotSpawn&&!publication.Available());

    // The same endpoint can be advertised by a clean replacement.
    publication.Launch([&]{publication.Run([&]{assert(publication.Available());});});
    assert(!publication.Available());
}
