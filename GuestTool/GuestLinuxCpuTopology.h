// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace NanaBox::GuestLinuxCpuTopology
{
    constexpr std::size_t MaximumListBytes=384;
    constexpr unsigned MaximumOrdinal=1048575, MaximumNodes=32;
    enum class State { Observed, NotReported, Unreadable, Invalid, LimitExceeded, Partial };
    inline char const* Name(State state) noexcept
    {
        switch(state)
        {
        case State::Observed: return "Observed";
        case State::NotReported: return "NotReported";
        case State::Unreadable: return "Unreadable";
        case State::Invalid: return "Invalid";
        case State::LimitExceeded: return "LimitExceeded";
        case State::Partial: return "Partial";
        }
        return "Unreadable";
    }
    struct Input { State Status; std::string Text; };
    struct Range { unsigned First, Last; };
    struct List
    {
        State Status=State::NotReported;
        std::string Text;
        std::vector<Range> Ranges;
        unsigned Count=0;
    };

    inline List Parse(Input input,bool allowEmpty=false)
    {
        List answer;
        answer.Status=input.Status;
        if(input.Status!=State::Observed)return answer;
        answer.Status=State::Invalid;
        if(input.Text.size()>MaximumListBytes){answer.Status=State::LimitExceeded;return answer;}
        if(input.Text.empty()||input.Text.back()!='\n')return answer;
        input.Text.pop_back();
        if(input.Text.empty()&&!allowEmpty)return answer;
        auto const end=input.Text.data()+input.Text.size();
        char const* cursor=input.Text.data();
        std::vector<Range> ranges;
        unsigned count=0;
        auto number=[&](unsigned& value)
        {
            if(cursor==end||*cursor<'0'||*cursor>'9')return false;
            auto result=std::from_chars(cursor,end,value);
            if(result.ec!=std::errc()||value>MaximumOrdinal)return false;
            cursor=result.ptr;
            return true;
        };
        while(cursor!=end)
        {
            Range next{};
            if(!number(next.First))return answer;
            next.Last=next.First;
            if(cursor!=end&&*cursor=='-')
            {
                ++cursor;
                if(!number(next.Last)||next.Last<next.First)return answer;
            }
            if(!ranges.empty()&&next.First<=ranges.back().Last)return answer;
            ranges.push_back(next);
            count+=next.Last-next.First+1;
            if(cursor==end)break;
            if(*cursor++!=','||cursor==end)return answer;
        }
        answer.Status=State::Observed;
        answer.Text=std::move(input.Text);
        answer.Ranges=std::move(ranges);
        answer.Count=count;
        return answer;
    }

    inline Input Read(std::string const& path)
    {
        auto close=[](std::FILE* file){std::fclose(file);};
        std::unique_ptr<std::FILE, decltype(close)> file(std::fopen(path.c_str(),"rb"),close);
        if(!file)return {errno==ENOENT||errno==ENOTDIR?State::NotReported:State::Unreadable,{}};
        std::array<char,MaximumListBytes+1> bytes{};
        auto delivered=std::fread(bytes.data(),1,bytes.size(),file.get());
        if(std::ferror(file.get()))return {State::Unreadable,{}};
        if(delivered>MaximumListBytes)return {State::LimitExceeded,{}};
        return {State::Observed,std::string(bytes.data(),delivered)};
    }
    struct Node { unsigned Id; List Cpus; };
    struct Topology
    {
        List OnlineCpus;
        State Numa=State::NotReported;
        std::vector<Node> Nodes;
    };

    template<class Reader>
    Topology Inspect(Reader read)
    {
        Topology result;
        result.OnlineCpus=Parse(read("/sys/devices/system/cpu/online"));
        auto nodes=Parse(read("/sys/devices/system/node/online"));
        result.Numa=nodes.Status;
        if(nodes.Status!=State::Observed)return result;
        if(nodes.Count>MaximumNodes){result.Numa=State::LimitExceeded;return result;}
        for(auto const& range:nodes.Ranges)
            for(auto id=range.First;id<=range.Last;++id)
            {
                auto cpus=Parse(read("/sys/devices/system/node/node"+std::to_string(id)+"/cpulist"),true);
                if(cpus.Status!=State::Observed)result.Numa=State::Partial;
                result.Nodes.push_back({id,std::move(cpus)});
            }
        return result;
    }

    template<class Json>
    Json Describe(Topology const& topology)
    {
        auto describe=[](List const& list)
        {
            Json out={{"Status",Name(list.Status)}};
            if(list.Status==State::Observed)
            {
                out["CpuList"]=list.Text;
                out["Count"]=list.Count;
            }
            return out;
        };
        Json out={{"Source","LinuxGuestSysfs"},{"AtomicSnapshot",false},
            {"OnlineCpus",describe(topology.OnlineCpus)},{"Numa",{{"Status",Name(topology.Numa)}}}};
        if(topology.Numa==State::Observed||topology.Numa==State::Partial)
        {
            auto nodes=Json::array();
            for(auto const& node:topology.Nodes)nodes.push_back({{"NodeId",node.Id},{"Cpus",describe(node.Cpus)}});
            out["Numa"]["Nodes"]=std::move(nodes);
        }
        return out;
    }
}
