#include "NativeCheckpointRecoveryPolicy.h"
#include <iostream>
#include <string>

namespace
{
    using Json=nlohmann::json;
    int Checks=0,Failures=0;
    void Check(bool value,char const* name)
    {++Checks;if(value)return;++Failures;std::cerr<<"FAIL: "<<name<<'\n';}
    template<class Action> bool Rejects(Action&& action)
    {try{action();}catch(...){return true;}return false;}
    Json Disk(std::string state)
    {return {{"ControllerId","SCSI-0"},{"Location",0},{"PivotState",std::move(state)}};}
    Json Prepared(std::initializer_list<std::string> states={"Prepared"})
    {
        Json disks=Json::array();for(auto const& state:states)disks.push_back(Disk(state));
        return {{"OnlineCapture",true},{"CutConfirmed",false},{"CreatedDisks",std::move(disks)}};
    }
    Json Confirmed()
    {
        auto payload=Prepared({"Confirmed"});payload["CutConfirmed"]=true;
        payload["NextConfiguration"]={{"Name","fixture"}};
        payload["Checkpoint"]={{"Id","checkpoint"}};return payload;
    }
    void TestInitialPreparationMayBeRetired()
    {
        auto empty=Prepared({});
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(empty);}),
            "empty initial preparation is accepted for stopped retirement");
        auto one=Prepared();
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(one);}),
            "one wholly Prepared disk is accepted for stopped retirement");
        auto many=Prepared({"Prepared","Prepared","Prepared"});
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(many);}),
            "multiple wholly Prepared disks are accepted for stopped retirement");
    }
    void TestConfirmedCutRequiresCompleteDiskState()
    {
        auto complete=Confirmed();
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(complete);}),
            "nonempty all-Confirmed cut with both publication records is accepted for later verification");
        auto empty=Confirmed();empty["CreatedDisks"]=Json::array();
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(empty);}),
            "CutConfirmed with no disk rows is rejected");
        auto mixed=Confirmed();mixed["CreatedDisks"].push_back(Disk("Prepared"));
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(mixed);}),
            "CutConfirmed cannot hide a Prepared disk in a multi-disk cut");
        auto unknown=Confirmed();unknown["CreatedDisks"][0]["PivotState"]="Unknown";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(unknown);}),
            "CutConfirmed cannot hide an unknown disk state");
    }
    void TestUnknownAndContradictoryStatesFailClosed()
    {
        for(auto const& state:{"Attempted","Unknown","FutureState"})
        {
            auto payload=Prepared({state});
            Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
                "an attempted or unknown pivot is rejected even with CutConfirmed false");
        }
        auto confirmedWithoutCut=Prepared({"Confirmed"});
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(confirmedWithoutCut);}),
            "a Confirmed pivot without CutConfirmed is rejected");
        auto noPublication=Confirmed();noPublication.erase("NextConfiguration");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(noPublication);}),
            "a confirmed cut missing NextConfiguration is rejected");
        noPublication=Confirmed();noPublication.erase("Checkpoint");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(noPublication);}),
            "a confirmed cut missing Checkpoint is rejected");
        auto checkpointBeforeCut=Prepared();checkpointBeforeCut["Checkpoint"]={{"Id","checkpoint"}};
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(checkpointBeforeCut);}),
            "an unconfirmed cut carrying Checkpoint publication data is rejected");
        auto configBeforeCut=Prepared();configBeforeCut["NextConfiguration"]={{"Name","fixture"}};
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(configBeforeCut);}),
            "an unconfirmed cut carrying NextConfiguration is rejected");
    }
    void TestMalformedAndOversizedPayloadsFailClosed()
    {
        Check(Rejects([]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(Json::object());}),
            "missing CreatedDisks and CutConfirmed fields are rejected");
        auto payload=Prepared();payload.erase("CutConfirmed");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "missing CutConfirmed is rejected");
        payload=Prepared();payload["CutConfirmed"]="false";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "non-boolean CutConfirmed is rejected");
        payload=Prepared();payload["CreatedDisks"]="not-an-array";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "non-array CreatedDisks is rejected");
        payload=Prepared();payload["CreatedDisks"]=Json::array();
        for(unsigned i=0;i<257;++i)payload["CreatedDisks"].push_back(Disk("Prepared"));
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "a journal beyond the supported 256 SCSI disk rows is rejected");
    }
}

int main()
{
    TestInitialPreparationMayBeRetired();
    TestConfirmedCutRequiresCompleteDiskState();
    TestUnknownAndContradictoryStatesFailClosed();
    TestMalformedAndOversizedPayloadsFailClosed();
    std::cout<<"Native checkpoint recovery policy checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
