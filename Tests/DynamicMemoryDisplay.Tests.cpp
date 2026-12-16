#include <nlohmann/json.hpp>
#include "../NanaBox/DynamicMemoryDisplay.h"

int main()
{
    using namespace NanaBox;
    using E=DynamicMemoryDisplayedEvidence;
    using Json=nlohmann::json;
    Json snapshot=Json::parse(R"({"AssignedMiB":512,"TargetMiB":704,"PendingTargetMiB":640})");
    auto state=ReadDynamicMemoryDisplay(snapshot);
    if(state.Evidence!=E::Legacy||state.AssignedMiB!=512||state.AgeSeconds||state.PendingTargetMiB!=640)return 1;
    snapshot["AssignmentEvidence"]=Json::parse(R"({"Condition":"ResizePending","AgeSeconds":0})");
    state=ReadDynamicMemoryDisplay(snapshot);
    if(state.Evidence!=E::Pending||state.AssignedMiB!=512||state.AgeSeconds!=0||state.PendingTargetMiB!=640)return 2;
    snapshot["AssignmentEvidence"]=Json::parse(R"({"Condition":"ResizeUnconfirmed","AgeSeconds":50})");
    state=ReadDynamicMemoryDisplay(snapshot);
    if(state.Evidence!=E::Unconfirmed||state.AssignedMiB!=512||state.AgeSeconds!=50||
        state.PendingTargetMiB!=640||state.RequestedTargetMiB!=704)return 3;
    snapshot["AssignmentEvidence"]=Json::parse(R"({"Condition":"Unavailable","AgeSeconds":2})");
    state=ReadDynamicMemoryDisplay(snapshot);
    if(state.AssignedMiB||state.PendingTargetMiB||state.AgeSeconds)return 4;
    snapshot["AssignmentEvidence"]=Json::parse(R"({"Condition":"LastObserved","AgeSeconds":1.0})");
    if(ReadDynamicMemoryDisplay(snapshot).AssignedMiB)return 5;
    Json direct={{"AssignedMiB",512},{"TargetMiB",704},{"PendingTargetMiB",640},
        {"AssignmentEvidence",{{"Condition","ResizeUnconfirmed"},{"AgeSeconds",0}}}};
    state=ReadDynamicMemoryDisplay(direct);
    if(state.AssignedMiB!=512||state.AgeSeconds!=0||state.PendingTargetMiB!=640||state.RequestedTargetMiB!=704)return 6;
    direct["AssignedMiB"]=-1;direct["TargetMiB"]=true;direct["PendingTargetMiB"]=640.0;
    state=ReadDynamicMemoryDisplay(direct);
    if(state.AssignedMiB||state.RequestedTargetMiB||state.PendingTargetMiB)return 7;
}
