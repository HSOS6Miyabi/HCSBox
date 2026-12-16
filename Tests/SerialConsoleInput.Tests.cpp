// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/SerialConsoleInput.h"
#include <cassert>

int main()
{
    NanaBox::SerialConsoleInput input;
    std::string q;
    auto put=[&](char16_t unit,unsigned repeat=1,unsigned limit=64)
    {return input.Append(unit,repeat,q,limit);};
    assert(put(0xdc00)&&q.empty());
    assert(put(0xd800)&&put(u'A',2)&&q=="AA");
    assert(put(u'\u00a2')&&put(u'\u4e2d')&&q=="AA\xc2\xa2\xe4\xb8\xad");
    q.clear();
    assert(put(0xd83d,3)&&q.empty());
    assert(put(0xde00,2)&&q=="\xf0\x9f\x98\x80\xf0\x9f\x98\x80");
    q.clear();
    assert(put(0xd800)&&put(0xdbff)&&put(0xdfff)&&q=="\xf4\x8f\xbf\xbf");
    q.clear();
    assert(put(0xd83d));input.Reset(); // disconnected/status edge discards incomplete keys
    assert(put(0xde00)&&q.empty());
    assert(put(u'B',1,1)&&q=="B");
    assert(!put(u'\u00a2',2,4)&&q=="B"); // overflow never partially queues
    assert(put(0xd83d,2)&&!put(0xde00,2,5)&&q=="B");
    assert(put(0xde00)&&q=="B"); // overflow consumed the completed code point
    assert(put(u'Z',0)&&q=="B");
    using Nav=NanaBox::SerialConsoleInput::Navigation;
    q.clear();
    assert(put(0xd83d)); // An intervening navigation key discards incomplete text.
    assert(input.AppendNavigation(Nav::Up,2,q,6)&&q=="\x1b[A\x1b[A");
    assert(put(0xde00)&&q=="\x1b[A\x1b[A");
    assert(!input.AppendNavigation(Nav::Delete,1,q,9)&&q=="\x1b[A\x1b[A");
    assert(input.AppendNavigation(Nav::Delete,1,q,10)&&q=="\x1b[A\x1b[A\x1b[3~");
    assert(input.AppendNavigation(Nav::Home,0,q,10)&&q.size()==10);
}
