// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <string>
#include <set>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace NanaBox::HcsMigration
{
// Pure journal admission: no runtime epoch supplied by a caller can release a
// source identity which has committed or may still own a migration session.
inline bool SourceStartFenced(nlohmann::json const& journal,std::string const& namespaceId,std::string const& kernelId)
{
    using Json=nlohmann::json;
    auto invalid=[](){throw std::invalid_argument("Invalid migration source-start evidence");};
    auto number=[&](Json const& value)->std::uint64_t
    {
        if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0))invalid();
        return value.get<std::uint64_t>();
    };
    auto id=[&](Json const& value)
    {
        auto text=value.get<std::string>();bool nonzero=false;
        if(text.size()!=36)invalid();
        for(std::size_t i=0;i<text.size();++i)
        {
            auto c=text[i];bool separator=i==8||i==13||i==18||i==23;
            if(separator?c!='-':!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))invalid();
            if(!separator&&c!='0')nonzero=true;
        }
        if(!nonzero)invalid();return text;
    };
    auto folded=[](std::string text)
    {for(auto& c:text)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');return text;};
    auto identity=[&](Json const& value,bool emptyAllowed)
    {
        auto text=value.get<std::string>();
        if((!emptyAllowed&&text.empty())||text.size()>1024||text.find('\0')!=text.npos||text.find('\n')!=text.npos||text.find('\r')!=text.npos)invalid();
        return folded(std::move(text));
    };
    if(!journal.is_object()||journal.size()!=3||number(journal.at("Version"))!=1||
        !journal.at("Sessions").is_array()||journal.at("Sessions").size()>256)invalid();
    (void)number(journal.at("Revision"));
    auto expectedNamespace=identity(Json(namespaceId),true),expectedKernel=identity(Json(kernelId),false);
    std::set<std::string> epochs;bool fenced=false;
    for(auto const& entry:journal.at("Sessions"))
    {
        if(!entry.is_object()||entry.size()!=11)invalid();
        for(auto field:{"SessionId","TargetId","RequestId"})(void)id(entry.at(field));
        auto epoch=folded(id(entry.at("SourceRuntimeId")));
        auto ns=identity(entry.at("NamespaceId"),true),kernel=identity(entry.at("SourceKernelId"),false);
        if(!epochs.emplace(ns+"\n"+kernel+"\n"+epoch).second)invalid();
        auto phase=entry.at("Phase").get<std::string>(),action=entry.at("PendingAction").get<std::string>(),next=entry.at("NextPhase").get<std::string>();
        auto status=number(entry.at("HResult"));if(status>UINT32_MAX||!entry.at("NativeSubmitted").is_boolean())invalid();
        bool submitted=entry.at("NativeSubmitted").get<bool>();
        static std::set<std::string> const phases{"Idle","Intent","Pending","Initialized","Started","Transferred","SourceStopped",
            "Uncertain","RecoveryFinalized","Recovered","TargetCommitIntent","TargetCommitUncertain","TargetActivating","Completed"};
        if(!phases.count(phase))invalid();
        static std::set<std::string> const actions{"","Initialize","Start","Transfer","Finalize","Recover","ResumeRecovered","CommitTarget"};
        if(!actions.count(action)||(!next.empty()&&!phases.count(next)))invalid();
        // Plan/Inspect never create sessions. Only an unambiguous empty Idle
        // record is equivalent to never having reached a native-call intent.
        bool neverSubmitted=phase=="Idle"&&!submitted&&action.empty()&&next.empty()&&status==0;
        // This protected journal shape is emitted only after the retained
        // Resume operation succeeds and a fresh source query proves Running.
        bool recovered=phase=="Recovered"&&submitted&&action=="ResumeRecovered"&&next=="Recovered"&&status==0;
        if(ns==expectedNamespace&&kernel==expectedKernel&&!neverSubmitted&&!recovered)fenced=true;
    }
    return fenced;
}
}
