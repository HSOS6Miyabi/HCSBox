// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/SerialBrokerStatusQueue.h"
#include "../NanaBox/SerialConsoleStatusOrder.h"
#include <cassert>
#include <vector>

using NanaBox::SerialBrokerStatusQueue::Enqueue;
int main()
{
    std::string last,queued,sending;
    assert(Enqueue(last,queued,"connected\n"));
    assert(Enqueue(last,queued,"connected\n")&&queued=="connected\n");
    sending.swap(queued); // first overlapped write stalls
    assert(Enqueue(last,queued,"connected\n")&&queued.empty()); // duplicate after in-flight swap
    assert(Enqueue(last,queued,"paused\n"));
    assert(Enqueue(last,queued,"paused\n")); // no repeated poll duplicates
    assert(Enqueue(last,queued,"missing\n"));
    assert(Enqueue(last,queued,"denied\n"));
    assert(Enqueue(last,queued,"connected\n"));
    assert(Enqueue(last,queued,"connected\n")); // reconnect remains distinct from the in-flight initial connect
    assert(sending=="connected\n"&&queued=="paused\nmissing\ndenied\nconnected\n");

    NanaBox::SerialConsoleStatusOrder::Status client;
    std::vector<std::string> seen;
    auto feed=[&](std::string_view bytes)
    {return client.Feed(bytes,[]{},[&](std::string_view line){seen.emplace_back(line);return 0u;},13u);};
    assert(feed(sending)==0&&client.CanSend(false));
    assert(feed(std::string_view(queued).substr(0,3))==0&&!client.CanSend(false));
    assert(feed(std::string_view(queued).substr(3))==0&&client.CanSend(false));
    assert((seen==std::vector<std::string>{"connected","paused","missing","denied","connected"}));

    last.clear();queued.clear();sending.clear();
    assert(Enqueue(last,queued,"busy\n",5)&&last=="busy\n");
    assert(Enqueue(last,queued,"busy\n",5)); // exact limit, duplicate harmless
    assert(!Enqueue(last,queued,"paused\n",5)&&queued=="busy\n"&&last=="busy\n");
    last.clear();queued.clear(); // a fresh listener cannot inherit old transitions
    assert(Enqueue(last,queued,"waiting\n",8)&&queued=="waiting\n");
}
