#include "../NanaBox/DelegatedColdStartPathRules.h"
#include <cassert>
#include <string_view>
int main()
{
    using NanaBox::DelegatedColdStart::IsOrdinaryDrivePath;
    for (auto valid : {LR"(C:\)", LR"(D:\Protected VM\registration.7b)", LR"(z:\Program Files\NanaBox.exe)"})
        assert(IsOrdinaryDrivePath(valid));
    for (auto invalid : {LR"(\host\share\x)", LR"(\?\C:\foo)", LR"(\.\C:\foo)",
        LR"(\?\UNC\host\share\x)", LR"(a:foo)", L"x", LR"(C:/foo)", LR"(C:\foo:stream)",
        LR"(C:\foo\..\bar)", LR"(C:\foo\.\bar)", LR"(C:\foo.\bar)", LR"(C:\foo \bar)",
        LR"(C:\foo\\bar)", LR"(C:\foo\)", LR"(C:\ foo)", LR"(C:\foo?)"})
        assert(!IsOrdinaryDrivePath(invalid));
    wchar_t const hidden[] = {L'C', L':', L'\\', L'a', 0, L'b'};
    assert(!IsOrdinaryDrivePath(std::wstring_view(hidden, 6)));
}
