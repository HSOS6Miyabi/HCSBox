// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcsContainerRecoveryEvidence.h"
using namespace NanaBox::HcsContainers::RecoveryEvidence;
int main()
{
    constexpr auto id="761bbd10-dc19-482e-9c60-b7ee44be0842";
    static_assert(CompareId(id,id)==InventoryId::Exact);
    static_assert(CompareId(id,"")==InventoryId::Invalid);
    static_assert(CompareId(id,std::string_view("a\0b",3))==InventoryId::Invalid);
    static_assert(CompareId(id,"external-container")==InventoryId::Unrelated);
    static_assert(CompareId(id,"{761BBD10-DC19-482E-9C60-B7EE44BE0842}")==InventoryId::Ambiguous);
    static_assert(CompareId(id,"761bbd10-dc19-482e-9c60-b7ee44be0843")==InventoryId::Unrelated);
    static_assert(AbsenceLeavesCreateUncertain(false,"Create","Pending",false,true));
    static_assert(AbsenceLeavesCreateUncertain(false,"Create","Uncertain",false,true));
    static_assert(!AbsenceLeavesCreateUncertain(false,"Create","Complete",false,true));
    static_assert(!AbsenceLeavesCreateUncertain(false,"Create","Uncertain",false,false));
    static_assert(!AbsenceLeavesCreateUncertain(true,"Create","Uncertain",false,true));
    static_assert(!AbsenceLeavesCreateUncertain(false,"Delete","Uncertain",false,true));
    static_assert(!AbsenceLeavesCreateUncertain(false,"Create","Uncertain",true,true));
}
