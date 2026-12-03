// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Mile.Json.h>
#include "HcsContainerTypedOptions.h"
#include <iostream>
#include <vector>

using Json=nlohmann::json;
namespace Options=NanaBox::ContainerOptions;
namespace Extras=NanaBox::ContainerExtras;

namespace
{
unsigned Checks=0,Failures=0;
void Expect(bool value,char const* name)
{++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<name<<"\n";}}
template<class F>bool Throws(F&& callback)
{try{callback();return false;}catch(...){return true;}}

Json Base()
{
    return {{"Processor",{{"Mode","Default"},{"Value",0}}},{"Networking",nullptr},{"HvSocket",nullptr}};
}
Json Mappings()
{
    return {{"Directories",Json::array()},
        {"Pipes",Json::array({Json{{"ExportId","0a020000-0000-0000-0000-000000000031"},
            {"ContainerPipeName","pipe-alpha"}}})}};
}
Json RegistryExtras()
{
    auto const& com="86e0d1e0-8089-11d0-9ce4-08003e301f73";
    Json iface={{"type","ClassGuid"},{"identifier",com},{"recurse",false}};
    Json trigger={{"name","ParentSerial"},{"interface_class",Json::array({iface})}};
    Json category={{"name","ChildSerial"},{"interface_class",Json::array({iface})}};
    Json device={{"requires_driverstore",false},{"device_category",Json::array({category})},
        {"device_instance",Json::array()}};
    Json extension={{"device_category",trigger},{"namespace",{{"device",device}}}};
    return {{"RegistryChanges",{{"AddValues",Json::array({Json{
        {"Key",{{"Hive","Software"},{"Name","Vendor\\Product"},{"Volatile",false}}},
        {"Name","Color"},{"Type","String"},{"StringValue","blue"}}})},{"DeleteKeys",Json::array()}}},
        {"AssignedDevices",Json::array({Json{{"Type","ClassGuid"},{"InterfaceClassGuid",com}}})},
        {"AdditionalDeviceNamespace",{{"device_extension",Json::array({extension})}}}};
}
void CombinationChecks()
{
    auto three=Base();
    auto parsed3=Options::Parse(three);
    Expect(!parsed3.Configured()&&Options::Describe(parsed3)==three,
        "legacy three-field options remain unconfigured and round trip exactly");

    auto four=Base();four["MappedResources"]=Mappings();
    auto parsed4=Options::Parse(four);
    Expect(parsed4.Mappings.Pipes.size()==1&&parsed4.Extras.Configured()==false,
        "four-field shape configures mappings without registry/device extras");
    Expect(Options::Describe(parsed4)==four&&Options::Describe(Options::Parse(Options::Describe(parsed4)))==four,
        "four-field mapped options survive typed describe and reparse");

    auto six=Base();auto extras=RegistryExtras();
    for(auto const& [key,value]:extras.items())six[key]=value;
    auto parsed6=Options::Parse(six);
    Expect(!parsed6.Mappings.Configured()&&parsed6.Extras.Configured()&&
        parsed6.Extras.Devices.size()==1&&parsed6.Extras.Extensions.size()==1,
        "six-field shape configures registry changes, assigned devices and namespace extras without mappings");
    Expect(Options::Describe(parsed6)==six&&Options::Describe(Options::Parse(Options::Describe(parsed6)))==six,
        "six-field registry/device options survive typed describe and reparse");

    auto seven=four;for(auto const& [key,value]:extras.items())seven[key]=value;
    auto parsed7=Options::Parse(seven);
    Expect(parsed7.Mappings.Pipes.size()==1&&parsed7.Extras.Changes.has_value(),
        "seven-field shape retains both mapped resources and registry changes");
    auto saved=Options::Describe(parsed7);
    Expect(saved==seven&&saved.contains("MappedResources")&&saved.contains("RegistryChanges")&&
        saved.contains("AssignedDevices")&&saved.contains("AdditionalDeviceNamespace"),
        "seven-field serialization does not overwrite either feature group");
    auto reparsed7=Options::Parse(saved);
    Expect(reparsed7.Mappings.Pipes.size()==1&&reparsed7.Extras.Changes.has_value()&&
        Options::Describe(reparsed7)==seven,"seven-field mapping and registry/device state round trip together");
    auto native=Options::Native(reparsed7);
    Expect(native.at("RegistryChanges").at("AddValues").at(0).at("StringValue")=="blue"&&
        native.at("AssignedDevices").at(0).at("InterfaceClassGuid")=="86e0d1e0-8089-11d0-9ce4-08003e301f73"&&
        !native.at("AssignedDevices").at(0).contains("Type")&&native.contains("AdditionalDeviceNamespace")&&
        !native.contains("MappedResources"),
        "native options retain registry/device payload while path mapping remains an independent admission input");
}
Json sevenForUnknown();
void PartialAndUnknownChecks()
{
    auto extras=RegistryExtras();
    for(auto const& field:std::vector<std::string>{"RegistryChanges","AssignedDevices","AdditionalDeviceNamespace"})
    {
        auto partial=Base();partial[field]=extras.at(field);
        Expect(Throws([&]{(void)Options::Parse(partial);}),"each lone Extras field is rejected as partial");
    }
    for(auto const& missing:std::vector<std::string>{"RegistryChanges","AssignedDevices","AdditionalDeviceNamespace"})
    {
        auto partial=Base();for(auto const& [key,value]:extras.items())if(key!=missing)partial[key]=value;
        Expect(Throws([&]{(void)Options::Parse(partial);}),"each two-of-three Extras combination is rejected");
    }
    auto mappedPartial=Base();mappedPartial["MappedResources"]=Mappings();
    mappedPartial["RegistryChanges"]=extras.at("RegistryChanges");
    Expect(Throws([&]{(void)Options::Parse(mappedPartial);}),
        "mapped four-field shape also rejects a partial Extras group");

    auto unknown3=Base();unknown3["Unexpected"]=true;
    Expect(Throws([&]{(void)Options::Parse(unknown3);}),"three-field branch rejects unknown options");
    auto unknown4=Base();unknown4["MappedResources"]=Mappings();unknown4["Unexpected"]=true;
    Expect(Throws([&]{(void)Options::Parse(unknown4);}),"mapped branch rejects unknown options");
    auto unknown6=Base();for(auto const& [key,value]:extras.items())unknown6[key]=value;unknown6["Unexpected"]=true;
    Expect(Throws([&]{(void)Options::Parse(unknown6);}),"Extras branch rejects unknown options");
    auto unknown7=sevenForUnknown();
    Expect(Throws([&]{(void)Options::Parse(unknown7);}),"combined branch rejects unknown options");

    auto nestedExtras=extras;nestedExtras["RegistryChanges"]["Unexpected"]=1;
    auto nested=Base();for(auto const& [key,value]:nestedExtras.items())nested[key]=value;
    Expect(Throws([&]{(void)Options::Parse(nested);}),"registry subdocument rejects unknown fields");
    auto nestedMapping=Base();nestedMapping["MappedResources"]=Mappings();nestedMapping["MappedResources"]["Unexpected"]=1;
    Expect(Throws([&]{(void)Options::Parse(nestedMapping);}),"mapping subdocument rejects unknown fields");
}
Json sevenForUnknown()
{
    auto value=Base();value["MappedResources"]=Mappings();for(auto const& [key,entry]:RegistryExtras().items())value[key]=entry;
    value["Unexpected"]=true;return value;
}
}

int main()
{
    CombinationChecks();PartialAndUnknownChecks();
    std::cout<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
