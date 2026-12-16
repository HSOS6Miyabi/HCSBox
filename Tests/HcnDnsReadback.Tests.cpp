// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcnDnsReadback.h"
#include <nlohmann/json.hpp>
#include <cassert>

int main()
{
    using Json=nlohmann::json;
    using NanaBox::HcnDnsReadback::Compare;
    Json expected={{"Domain","example.test"},{"Search",Json::array({"a.test","b.test"})},
        {"ServerList",Json::array({"192.0.2.53","2001:db8::53"})},{"Options",Json::array()}};
    Json properties={{"Dns",expected}};
    auto result=Compare(expected,properties);
    assert(result.at("Status")=="Matches"&&result.at("Fields").size()==4);
    assert(result.at("Fields").at("ServerList")==Json({{"Status","Matches"}}));
    properties["Dns"]["Search"]=Json::array({"b.test","a.test"});
    properties["Dns"].erase("Options");
    result=Compare(expected,properties);
    assert(result.at("Status")=="Differs");
    assert(result.at("Fields").at("Search").at("Status")=="Differs");
    assert(result.at("Fields").at("Options").at("Status")=="Unavailable");
    properties["Dns"]=expected;
    properties["Dns"]["Domain"]=false;
    properties["Dns"]["ServerList"]=Json::array({53});
    result=Compare(expected,properties);
    assert(result.at("Status")=="Unavailable");
    assert(!result.at("Fields").at("Domain").contains("Observed"));
    assert(!result.at("Fields").at("ServerList").contains("Observed"));
    assert(Compare(Json{{"Search",expected.at("Search")}},properties).at("Status")=="Matches");
    assert(Compare(expected,Json::object()).at("Status")=="Unavailable");
    assert(Compare(expected,Json{{"Dns",nullptr}}).at("Status")=="Unavailable");
    assert(Compare(Json::object(),properties).at("Status")=="NoExplicitFields");
}
