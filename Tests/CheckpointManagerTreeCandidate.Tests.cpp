#include "../NanaBox/CheckpointManagerTreeCandidate.h"

int main()
{
    using namespace NanaBox;
    using Json=nlohmann::json;
    Json good{{"Revision",12},{"CurrentParentId","leaf"},{"Checkpoints",Json::array({
        Json{{"Id","parent"},{"Name","Parent"}},
        Json{{"Id","leaf"},{"ParentId","parent"},{"Name","Leaf"},{"StateCaptureStatus","Malformed"}}})}};
    auto current=StageCheckpointManagerTree(good);
    if(current.Revision!=12||current.CurrentLeaf!="leaf"||current.Layout.Roots.size()!=1||
        current.StateRecords.at("leaf")!=NativeCheckpointStateRecord::Malformed)return 1;
    auto reject=[&](Json const& invalid)
    {
        try {auto staged=StageCheckpointManagerTree(invalid);current=std::move(staged);}
        catch(std::exception const&){return current.Revision==12&&current.CurrentLeaf=="leaf";}
        return false;
    };
    auto invalid=good;invalid.erase("Revision");if(!reject(invalid))return 2;
    for(auto const& rev:{Json(-1),Json(0.0),Json(true),Json("12"),Json()})
    {invalid=good;invalid["Revision"]=rev;if(!reject(invalid))return 3;}
    invalid=good;invalid["Revision"]=13;invalid["Checkpoints"][1]["Name"]=true;if(!reject(invalid))return 4;
    invalid=good;invalid["Revision"]=13;invalid["Checkpoints"][1]["ParentId"]="missing";if(!reject(invalid))return 5;
    invalid=good;invalid["Revision"]=13;invalid["Checkpoints"][1]["Id"]="parent";if(!reject(invalid))return 6;
    invalid=good;invalid["Revision"]=13;invalid["Policy"]=Json::array();if(!reject(invalid))return 7;
    good["Revision"]=std::uint64_t{9223372036854775808ULL};good["CurrentParentId"]="parent";
    auto next=StageCheckpointManagerTree(good);
    if(next.Revision!=9223372036854775808ULL||!next.CurrentLeaf.empty())return 8;
}
