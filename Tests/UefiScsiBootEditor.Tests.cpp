// c++ -std=c++17 -Wall -Wextra -Werror Tests/UefiScsiBootEditor.Tests.cpp -o test
#include "../NanaBox/UefiScsiBootEditor.h"
#include <cassert>

using namespace NanaBox::UefiScsiBootEditor;
using NanaBox::UefiScsiBoot::Slot;
int main()
{
    constexpr auto disk = "59359ea4-c529-43d8-864f-b8cc05bef6a6";
    constexpr auto iso = "{6A7515B3-DF11-40C4-AAE6-EB2DCB15A52B}";
    constexpr auto empty = "446c327d-fcb8-4705-8fad-72008a20f8ab";
    constexpr auto secondLun = "f9aece7c-4c3c-4049-9fb1-1e43be9e7c75";
    std::vector<std::string_view> controllers{iso,empty,disk,secondLun,"Display Name"};
    std::vector<Slot> slots{{disk,0,true},{iso,0,true},{empty,0,false},{secondLun,1,true},{"Display Name",0,true}};
    auto candidates = Choices(controllers,slots);
    assert(candidates.size() == 2 && candidates[0] == iso && candidates[1] == disk);
    assert(RetainedChoice(candidates,"") == -1);
    assert(RetainedChoice(candidates,"6a7515b3-df11-40c4-aae6-eb2dcb15a52b") == 0);
    assert(RetainedChoice(candidates,disk) == 1);
    slots[0].HasBootableKindAndBacking=false;
    candidates=Choices(controllers,slots);
    assert(candidates.size() == 1 && RetainedChoice(candidates,disk) == -1);
    slots.push_back({iso,0,true});
    assert(Choices(controllers,slots).empty());
    assert(ConfiguredBacking("C:/disks/boot.vhdx") && ConfiguredBacking("C:/media/boot.iso"));
    assert(!ConfiguredBacking("") && !ConfiguredBacking(" \t") && !ConfiguredBacking(std::string_view("x\0y",3)));
    assert(StopChoice({}) == 0 && StopChoice(true) == 1 && StopChoice(false) == 2);
    assert(!ReadStopChoice(0) && ReadStopChoice(1) == true && ReadStopChoice(2) == false);
}
