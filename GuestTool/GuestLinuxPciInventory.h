// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace NanaBox::GuestLinuxPciInventory
{
    constexpr std::size_t MaximumScanned=1024, MaximumReported=64;
    enum class State { Observed, NotReported, Unreadable, Partial, LimitExceeded };
    inline char const* Name(State state) noexcept
    {
        switch(state)
        {
        case State::Observed:return "Observed";
        case State::NotReported:return "NotReported";
        case State::Unreadable:return "Unreadable";
        case State::Partial:return "Partial";
        case State::LimitExceeded:return "LimitExceeded";
        }
        return "Unreadable";
    }

    inline bool Hex(std::string_view digits) noexcept
    {
        return !digits.empty()&&digits.find_first_not_of("0123456789abcdefABCDEF")==digits.npos;
    }
    inline bool Address(std::string_view value) noexcept
    {
        return value.size()==12&&value[4]==':'&&value[7]==':'&&value[10]=='.'&&
            Hex(value.substr(0,4))&&Hex(value.substr(5,2))&&
            (value[8]=='0'||value[8]=='1')&&Hex(value.substr(8,2))&&
            value[11]>='0'&&value[11]<='7';
    }
    inline std::string FixedHexFile(std::filesystem::path const& path,std::size_t digits)
    {
        std::ifstream input(path,std::ios::binary);
        std::string text;
        for(char next;input.get(next);)
        {
            if(text.size()>=digits+3)return {};
            text+=next;
        }
        if(input.bad()||text.size()!=digits+3||text.back()!='\n'||
            text[0]!='0'||(text[1]!='x'&&text[1]!='X')||!Hex(std::string_view(text).substr(2,digits)))return {};
        text.pop_back();
        return text;
    }
    inline std::string Driver(std::filesystem::path const& path)
    {
        std::error_code error;
        auto name=std::filesystem::read_symlink(path,error).filename().string();
        if(error||name.empty()||name.size()>64||name=="."||name==".."||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")!=name.npos)return {};
        return name;
    }
    struct Function { std::string Bdf, Class, Vendor, Device, DriverName; };
    struct Inventory
    {
        State Status=State::Observed;
        std::vector<Function> Functions;
        std::size_t UnreadableOrInvalid=0;
    };
    inline Inventory Inspect(std::filesystem::path const& devices="/sys/bus/pci/devices")
    {
        namespace fs=std::filesystem;
        Inventory result;
        std::error_code error;
        fs::directory_iterator entry(devices,error),end;
        if(error)
        {
            result.Status=error==std::errc::no_such_file_or_directory?State::NotReported:State::Unreadable;
            return result;
        }
        std::size_t scanned=0;
        for(;entry!=end&&!error;entry.increment(error))
        {
            if(++scanned>MaximumScanned){result.Status=State::LimitExceeded;break;}
            auto const& path=entry->path();
            auto bdf=path.filename().string();
            if(!Address(bdf)){++result.UnreadableOrInvalid;continue;}
            auto type=FixedHexFile(path/"class",6);
            if(type.empty()){++result.UnreadableOrInvalid;continue;}
            if(type.compare(2,2,"03")==0)continue; // Preserve the independent display/GPU diagnostic.
            auto vendor=FixedHexFile(path/"vendor",4);
            auto device=FixedHexFile(path/"device",4);
            if(vendor.empty()||device.empty()){++result.UnreadableOrInvalid;continue;}
            if(result.Functions.size()==MaximumReported){result.Status=State::LimitExceeded;break;}
            result.Functions.push_back({std::move(bdf),std::move(type),std::move(vendor),std::move(device),Driver(path/"driver")});
        }
        if(result.Status==State::Observed&&(error||result.UnreadableOrInvalid))result.Status=State::Partial;
        std::sort(result.Functions.begin(),result.Functions.end(),[](auto const& left,auto const& right){return left.Bdf<right.Bdf;});
        return result;
    }
    template<class Json>
    Json Describe(Inventory const& inventory)
    {
        Json result={{"Source","LinuxGuestSysfs"},{"Scope","NonDisplayPciFunctions"},{"Status",Name(inventory.Status)}};
        if(inventory.Status==State::Observed||inventory.Status==State::Partial||inventory.Status==State::LimitExceeded)
        {
            result["UnreadableOrInvalid"]=inventory.UnreadableOrInvalid;
            auto functions=Json::array();
            for(auto const& function:inventory.Functions)
            {
                Json row={{"PciAddress",function.Bdf},{"Class",function.Class},{"Vendor",function.Vendor},{"Device",function.Device}};
                if(!function.DriverName.empty())row["Driver"]=function.DriverName;
                functions.push_back(std::move(row));
            }
            result["Functions"]=std::move(functions);
        }
        return result;
    }
}
