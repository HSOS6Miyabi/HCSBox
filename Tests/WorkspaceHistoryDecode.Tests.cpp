// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/WorkspaceHistoryDecode.h"
#include <cassert>

int main()
{
    using NanaBox::WorkspaceHistory::DecodePaths;
    auto equal=[](std::wstring const& left,std::wstring const& right){return left==right;};
    auto decode=[&](std::wstring_view value,std::size_t cap=30){return DecodePaths(value,cap,equal);};
    using namespace std::literals;
    assert((decode(L"a\0b\0a\0\0"sv)==std::vector<std::wstring>{L"a",L"b"}));
    assert((decode(L"a\0b\0\0"sv,1)==std::vector<std::wstring>{L"a"}));
    assert(decode(L"a\0"sv).empty());
    assert(decode(L"a\0\0b\0\0"sv).empty());
    assert(decode(L"a\0\0b\0\0"sv,1).empty());
    assert(decode(L"\0\0"sv).empty());
    assert(decode(L""sv).empty());
}
