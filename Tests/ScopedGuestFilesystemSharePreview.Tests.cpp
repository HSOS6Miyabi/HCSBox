#include <nlohmann/json.hpp>
#include "../NanaBox/ScopedGuestFilesystemSharePreview.h"

int main()
{
    using namespace NanaBox::ScopedGuestFilesystemShare;
    using Json=nlohmann::json;
    ExistingApproval grant{"01234567-1234-4abc-8def-0123456789ab","documents",17,true,false,{"S-1-5-21-1-2-3-1000","S-1-5-21-1-2-3-1001"}};
    std::set<std::string> local{"S-1-5-21-1-2-3-1000","S-1-5-21-1-2-3-1002"};
    Json input={{"Version",1},{"Enabled",true},{"VmId","01234567-1234-4abc-8def-0123456789ab"},{"Alias","documents"},{"ExpectedRevision",17},
        {"Folder",Json::array({"team","docs"})},{"Users",Json::array({"S-1-5-21-1-2-3-1000"})}};
    auto original=input;
    auto preview=Preview(input,grant,local);
    if(preview.at("ReadOnly")!=false||preview.at("RequestedOperations")!=Json::array({"Read","Write","Append"})||
        preview.at("Enabled")!=false||preview.at("Applied")!=false||preview.at("WriterAuthorized")!=false||
        preview.at("GuestRootPinned")!=false||input!=original)return 1;
    auto narrowed=input;narrowed["Operations"]=Json::array({"Read","Append"});
    if(Preview(narrowed,grant,local).at("RequestedOperations")!=narrowed.at("Operations"))return 16;
    auto disabled=Preview(Json{{"Version",1}},ExistingApproval{}, {});
    if(disabled.at("Enabled")!=false||disabled.contains("RequestedOperations"))return 2;
    auto rejects=[&](Json const& value)
    {
        try { (void)Preview(value,grant,local); } catch(std::exception const&) {return true;}
        return false;
    };
    auto change=input;change["ExpectedRevision"]=16;if(!rejects(change))return 3;
    change=input;change["VmId"]="other";if(!rejects(change))return 4;
    change=input;change["Alias"]="other";if(!rejects(change))return 5;
    change=input;change["Folder"]=Json::array({".."});if(!rejects(change))return 6;
    change=input;change["Folder"]=Json::array({"/root"});if(!rejects(change))return 7;
    change=input;change["Operations"]=Json::array({"Read","Delete"});if(!rejects(change))return 8;
    change=input;change["Users"]=Json::array({"S-1-5-21-1-2-3-1001"});if(!rejects(change))return 9;
    change["Users"]=Json::array({"S-1-5-21-1-2-3-1002"});if(!rejects(change))return 10;
    change["Users"]=Json::array({"S-1-1-0"});if(!rejects(change))return 11;
    change["Users"]=Json::array({"S-1-5-21-1-2-3-1000","S-1-5-21-1-2-3-1000"});if(!rejects(change))return 12;
    grant.ReadOnly=true;if(!rejects(input))return 13;
    input["ReadOnly"]=true;preview=Preview(input,grant,local);
    if(preview.at("ReadOnly")!=true||preview.at("RequestedOperations")!=Json::array({"Read"})||
        grant.Revision!=17||!grant.ReadOnly)return 14;
    input["Operations"]=Json::array({"Read","Append"});if(!rejects(input))return 15;
}
