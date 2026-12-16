// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <initializer_list>
#include <utility>

namespace NanaBox::HcnDnsReadback
{
    // The caller passes typed, validated DNS settings. Compare only explicit fields. In particular, missing fields
    // are not proof that a provider applied an explicit empty value. Preserve
    // list order, and do not infer aliases between schema revisions.
    template<class Json>
    Json Compare(Json const& requested, Json const& network)
    {
        Json result={{"Scope","ExplicitHcnNetworkDnsFields"},{"Status","Unavailable"},{"Fields",Json::object()}};
        auto& fields=result.at("Fields");
        auto dns=network.find("Dns");
        bool missing=false,differs=false;
        for(auto key:{"Domain","Search","ServerList","Options"})
        {
            auto expected=requested.find(key);
            if(expected==requested.end())continue;
            auto field=Json{{"Status","Unavailable"}};
            bool const stringField=expected->is_string();
            if(dns!=network.end()&&dns->is_object())
            {
                auto actual=dns->find(key);
                if(actual!=dns->end())
                {
                    bool valid=stringField?actual->is_string():actual->is_array();
                    if(valid&&!stringField)
                        for(auto const& entry:*actual)if(!entry.is_string()){valid=false;break;}
                    if(valid)
                    {
                        field["Status"]=*actual==*expected?"Matches":"Differs";
                    }
                }
            }
            if(field.at("Status")=="Unavailable")missing=true;
            if(field.at("Status")=="Differs")differs=true;
            fields[key]=std::move(field);
        }
        result["Status"]=fields.empty()?"NoExplicitFields":
            differs?"Differs":missing?"Unavailable":"Matches";
        return result;
    }
}
