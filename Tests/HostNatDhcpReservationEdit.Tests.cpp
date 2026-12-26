// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HostNatDhcpReservationEdit.h"
#include <cassert>
using namespace NanaBox::HostNatDhcp;
using namespace NanaBox::HostNatDhcp::ReservationEdit;

int main()
{
    std::string const revision="94bded89-b036-4bd9-8b2c-61897e5da984";
    std::string const next="a4c77857-1eb6-4fa2-a308-a3fa27a33bcc";
    std::string const mac="02-aa-11-22-33-44";
    Json settings={{"EnableNat",false},{"EnableDhcp",true},{"Network","192.168.50.0"},{"PrefixLength",24},
        {"Gateway","192.168.50.1"},{"PoolStart","192.168.50.10"},{"PoolEnd","192.168.50.100"},
        {"LeaseSeconds",3600},{"Dns",Json::array({"192.168.50.1"})},{"Mappings",Json::array()},
        {"Exclusions",Json::array({{{"Start","192.168.50.20"},{"End","192.168.50.22"}}})},
        {"Reservations",Json::array({{{"Mac","02AA11223344"},{"Address","192.168.50.15"}},
            {{"Mac","021122334455"},{"Address","192.168.50.16"}}})}};
    Json records=Json::array({{{"Id","scope1"},{"Revision",revision},{"Settings",settings}}});
    std::optional<Selection> draft;
    auto denied=[](auto action){try {action();}catch(std::exception const&){return;}assert(false);};
    denied([&]{BuildUpdate(draft,records,"scope1",mac,"");});
    draft=Capture(records,"scope1",mac);
    assert(draft->Address=="192.168.50.15"&&draft->Mac=="02aa11223344");
    auto update=BuildUpdate(draft,records,"scope1","02:AA:11:22:33:44","192.168.50.17");
    assert(update.at("ExpectedRevision")==revision&&update.at("Id")=="scope1");
    auto expected=settings;
    expected["Reservations"].erase(0);
    expected["Reservations"].push_back({{"Mac","02aa11223344"},{"Address","192.168.50.17"}});
    assert(update.at("Settings")==expected);
    denied([&]{BuildUpdate(draft,records,"scope1","021122334455","");});
    auto two=records;auto second=records.at(0);second["Id"]="scope2";two.push_back(second);
    denied([&]{BuildUpdate(draft,two,"scope2",mac,"");});
    auto duplicate=records;duplicate.push_back(records.at(0));
    denied([&]{Capture(duplicate,"scope1",mac);});
    denied([&]{Capture(records,"scope",mac);});
    denied([&]{Capture(records,"",mac);});
    auto wrongType=records;wrongType[0]["Id"]=42;
    denied([&]{Capture(wrongType,"42",mac);});
    wrongType[0]["Id"]=nullptr;
    denied([&]{Capture(wrongType,"scope1",mac);});

    auto later=records;later[0]["Revision"]=next;
    later[0]["Settings"]["Reservations"][0]["Address"]="192.168.50.18";
    denied([&]{BuildUpdate(draft,later,"scope1",mac,"");});
    auto differentSameRevision=later;differentSameRevision[0]["Revision"]=revision;
    denied([&]{BuildUpdate(draft,differentSameRevision,"scope1",mac,"");});
    draft=Capture(later,"scope1",mac);
    assert(draft->Address=="192.168.50.18");
    auto remove=BuildUpdate(draft,later,"scope1",mac,"");
    assert(remove.at("ExpectedRevision")==next&&remove.at("Settings").at("Reservations").size()==1);
    assert(remove.at("Settings").at("Reservations").at(0)==settings.at("Reservations").at(1));
    auto corrupt=later;corrupt[0]["Settings"]["Reservations"]=nullptr;
    auto displayed=draft->Address;
    draft.reset(); // Selection event invalidates admission before trying the new read.
    denied([&]{draft=Capture(corrupt,"scope1",mac);});
    assert(!draft&&displayed=="192.168.50.18");
    denied([&]{BuildUpdate(draft,later,"scope1",mac,"");});
    auto absent=Capture(later,"scope1","026655443322");
    assert(absent.Address.empty());
    assert(BuildUpdate(absent,later,"scope1","026655443322","").at("Settings")==later[0].at("Settings"));
    denied([&]{BuildUpdate(absent,later,"scope1","026655443322","192.168.50.16");});
}
