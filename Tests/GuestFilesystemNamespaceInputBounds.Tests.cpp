#define NOMINMAX
#include "../NanaBox/GuestFilesystemInventoryCollection.h"
#include <cstdint>
#include <iostream>
#include <string>

namespace
{
    using Json=nlohmann::json;
    unsigned Checks=0,Failures=0;
    void Check(bool value,char const* label)
    {
        ++Checks;
        if(!value){++Failures;std::cerr<<"FAIL: "<<label<<'\n';}
    }
    bool Rejects(std::string const& alias)
    {
        try
        {
            (void)NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t offset)
            {
                if(offset)throw std::runtime_error("unexpected page");
                return Json{{"Version",1},{"Success",true},{"Items",Json::array({
                    Json{{"Id","00000000-0000-4000-8000-000000000001"},{"Alias",alias}}})},
                    {"NextOffset",1},{"Complete",true},{"ServiceInstance",{{"ProcessId",1},{"ProcessCreationTime",1}}}};
            },[]{});
        }
        catch(...){return true;}
        return false;
    }
    void TestProductionAliasValidation()
    {
        for(auto const& alias:{std::string("."),std::string(".."),std::string("../escape"),
            std::string("..\\escape"),std::string("C:\\Windows"),std::string("\\\\server\\share"),
            std::string("/absolute"),std::string("nested/name"),std::string("nested\\name"),
            std::string("CON"),std::string("CON.txt"),std::string("LPT9.log"),
            std::string("trail."),std::string("trail "),std::string("semi;colon"),std::string("comma,name"),
            std::string("embedded\0nul",12),std::string("invalid-\xc0\xaf",9)})
            Check(Rejects(alias),"production inventory collector rejects traversal, path syntax, device names, control/encoding hazards");

        std::string maxAscii(200,'a');
        Check(!Rejects(maxAscii),"production collector accepts a safe 200-byte alias");
        Check(Rejects(maxAscii+"a"),"production collector rejects a 201-byte alias");
        std::string maxUtf8;
        for(unsigned i=0;i<100;++i)maxUtf8+="\xc3\xa9";
        Check(!Rejects(maxUtf8),"production collector accepts 200 UTF-8 bytes of multibyte alias");
        Check(Rejects(maxUtf8+"a"),"production collector rejects 201 UTF-8 bytes");
    }
    Json Entry(std::uint32_t id,std::string alias)
    {
        char guid[39]{};
        sprintf_s(guid,"00000000-0000-4000-8000-%012x",id);
        return {{"Id",guid},{"Alias",std::move(alias)}};
    }
    Json Page(Json items,std::uint32_t offset,bool complete)
    {
        auto count=items.size();
        return {{"Version",1},{"Success",true},{"Items",std::move(items)},
            {"NextOffset",static_cast<std::uint64_t>(offset)+count},{"Complete",complete},
            {"ServiceInstance",{{"ProcessId",9134},{"ProcessCreationTime",0xfedcba9876543210ull}}}};
    }
    void TestFailedPageInvocationIsolation()
    {
        bool returned=false;unsigned calls=0;
        try
        {
            auto partial=NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t offset)
            {
                ++calls;
                if(offset==0)
                {
                    Json items=Json::array();for(std::uint32_t i=0;i<8;++i)items.push_back(Entry(100+i,"old-"+std::to_string(i)));
                    return Page(std::move(items),0,false);
                }
                throw std::runtime_error("injected RPC failure after first page");
            },[]{});
            returned=partial.is_object();
        }
        catch(...){ }
        Check(!returned&&calls==2,"failed later RPC does not return a partial inventory result");

        auto fresh=NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t offset)
        {
            if(offset)throw std::runtime_error("unexpected page");
            return Page(Json::array({Entry(200,"fresh-only")}),0,true);
        },[]{});
        Check(fresh.at("Items").size()==1&&fresh.at("Items").at(0).at("Alias")=="fresh-only",
            "subsequent successful collection has no items retained from the failed invocation");
    }
}

int main()
{
    TestProductionAliasValidation();
    TestFailedPageInvocationIsolation();
    std::cout<<"GuestFilesystemNamespaceInputBounds checks="<<Checks<<" failures="<<Failures<<'\n';
    return Failures?1:0;
}
