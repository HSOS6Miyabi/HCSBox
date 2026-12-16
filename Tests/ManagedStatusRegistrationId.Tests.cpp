#include "../NanaBox/ManagedStatusRegistrationId.h"

int main()
{
    using NanaBox::ManagedStatusRegistrationId;
    auto const canonical=L"{01234567-abcd-ef01-2345-6789ABCDEF01}";
    if(ManagedStatusRegistrationId(canonical)!=canonical)return 1;
    if(ManagedStatusRegistrationId(L" \t01234567-abcd-ef01-2345-6789ABCDEF01\r\n")!=canonical)return 2;
    for(auto invalid:{L"",L" ",L"--json",L"{01234567-abcd-ef01-2345-6789ABCDEF01",
        L"01234567-abcd-ef01-2345-6789ABCDEF0g",L"01234567:abcd-ef01-2345-6789ABCDEF01",
        L"00000000-0000-0000-0000-000000000000",L"01234567-abcd-ef01-2345-6789ABCDEF01 abc"})
        if(!ManagedStatusRegistrationId(invalid).empty())return 3;
    std::wstring truncated=canonical;truncated.resize(80,L' ');
    if(!ManagedStatusRegistrationId(truncated).empty())return 4;
    truncated=canonical;truncated[15]=0;
    if(!ManagedStatusRegistrationId(truncated).empty())return 5;
}
