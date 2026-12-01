#include "pch.h"
#include "CheckpointArtifactMaintenance.h"
#include <iostream>

namespace
{
    using Json=nlohmann::json;
    using namespace NanaBox::CheckpointMaintenance;
    constexpr char Id[]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char Operation[]="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    constexpr char Disk[]="cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    constexpr char Volume[]="\\\\?\\Volume{11111111-1111-4111-8111-111111111111}\\";
    int Checks=0,Failures=0;
    void Check(bool value,char const* label){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<label<<'\n';}}
    template<class F> bool Rejects(F&& f){try{f();return false;}catch(...){return true;}}
    Json ReservationRow(char const* phase="Reserved",char const* intent="None")
    {
        std::string sourcePath="C:\\root\\"+std::string(Disk)+"\\scratch.vhdx";
        std::string targetPath="C:\\root\\mirror-"+std::string(Operation);
        std::string sourceVolume=std::string(Volume)+"root\\"+Disk+"\\scratch.vhdx";
        std::string targetVolume=std::string(Volume)+"root\\mirror-"+Operation;
        return {{"Version",1},{"Kind","OfflineVhdMirror"},{"Id",Id},{"OperationId",Operation},
            {"ManagedDiskId",Disk},{"InitialLedgerRevision",7},{"Revision",0},
            {"Owner",{{"ProcessId",42},{"ProcessCreationTime",123456},{"Incarnation","dddddddd-dddd-4ddd-8ddd-dddddddddddd"}}},
            {"Source",{{"BackingIdentity","1:0123456789abcdef0123456789abcdef"},{"Path",sourcePath},{"VolumePath",sourceVolume},{"DiskIdentifier","eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"}}},
            {"TargetDirectory",{{"Path",targetPath},{"VolumePath",targetVolume}}},
            {"DirectoryWitness",{{"Version",1},{"LayerId",Disk},{"DirectoryIdentity","2:fedcba9876543210fedcba9876543210"}}},
            {"Phase",phase},{"NativeIntent",intent},{"NativeOutcome",nullptr}};
    }
    Json Ledger(std::uint64_t schema=3)
    {Json result={{"ArtifactLedgerSchema",schema},{"Revision",8}};if(schema==3)result["MaintenanceReservations"]=Json::array();return result;}
    void TestSchemaAndActiveIdentity()
    {
        auto legacy=Ledger(1);legacy.erase("MaintenanceReservations");Validate(legacy);
        Check(!HasActive(legacy)&&ReservedIdentities(legacy).empty(),"schema 1 legacy catalog remains readable with no reservations");
        legacy["ArtifactLedgerSchema"]=2;Validate(legacy);Check(!HasActive(legacy),"schema 2 legacy catalog remains readable");
        legacy["MaintenanceReservations"]=Json::array();Check(Rejects([&]{Validate(legacy);}),"older schema refuses new reservation field");
        auto active=Ledger();active["MaintenanceReservations"].push_back(ReservationRow());Validate(active);
        Check(HasActive(active),"valid Reserved entry is active");
        auto ids=ReservedIdentities(active);Check(ids.size()==1&&ids.count("1:0123456789abcdef0123456789abcdef"),"active backing identity is reserved");
        Check(Rejects([&]{RequireIdentitiesAllowed(active,ids);}),"reference to reserved identity is rejected");
        RequireIdentitiesAllowed(active,{"1:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"});
        auto released=active;released["MaintenanceReservations"][0]["Phase"]="ReleasedUnsubmitted";
        Validate(released);Check(!HasActive(released)&&ReservedIdentities(released).empty(),"released-unsubmitted row is inactive and releases identity");
    }
    void TestSchema3FailClosed()
    {
        auto floatSchema=Ledger();floatSchema["ArtifactLedgerSchema"]=2.5;
        Check(Rejects([&]{Validate(floatSchema);}),"fractional artifact schema version is rejected as a non-integer");
        auto missing=Ledger();missing.erase("MaintenanceReservations");Check(Rejects([&]{Validate(missing);}),"schema 3 requires reservation array");
        auto malformed=Ledger();auto row=ReservationRow();row["Phase"]="Unknown";malformed["MaintenanceReservations"].push_back(row);
        Check(Rejects([&]{Validate(malformed);}),"unknown phase is rejected");
        malformed=Ledger();row=ReservationRow();row["NativeIntent"]="Break";malformed["MaintenanceReservations"].push_back(row);
        Check(Rejects([&]{Validate(malformed);}),"reserved phase cannot contain native intent");
        malformed=Ledger();row=ReservationRow();malformed["MaintenanceReservations"]={row,row};
        Check(Rejects([&]{Validate(malformed);}),"duplicate reservation and operation identity rejected");
        malformed=Ledger();row=ReservationRow();row["DirectoryWitness"]["Version"]=1.0;malformed["MaintenanceReservations"].push_back(row);
        Check(Rejects([&]{Validate(malformed);}),"directory witness version must be integer typed");
    }
    void TestTransitionsAndOwnerLoss()
    {
        auto before=Ledger();before["MaintenanceReservations"].push_back(ReservationRow());
        auto start=before;start["MaintenanceReservations"][0]["Phase"]="StartIntent";
        start["MaintenanceReservations"][0]["NativeIntent"]="Start";start["MaintenanceReservations"][0]["Revision"]=1;
        ValidateTransition(before,start);Check(HasActive(start),"Reserved to StartIntent transition accepted and stays active");
        auto lost=start;lost["MaintenanceReservations"][0]["Phase"]="OwnerLost";lost["MaintenanceReservations"][0]["Revision"]=2;
        ValidateTransition(start,lost);Check(HasActive(lost)&&ReservedIdentities(lost).size()==1,"OwnerLost preserves reservation and protects source identity");
        auto removed=start;removed["MaintenanceReservations"].clear();Check(Rejects([&]{ValidateTransition(start,removed);}),"reservation evidence cannot be removed");
        auto ownerChanged=start;ownerChanged["MaintenanceReservations"][0]["Owner"]["ProcessId"]=43;ownerChanged["MaintenanceReservations"][0]["Revision"]=2;
        Check(Rejects([&]{ValidateTransition(start,ownerChanged);}),"immutable owner change rejected");
        auto sourceChanged=start;sourceChanged["MaintenanceReservations"][0]["Source"]["BackingIdentity"]="3:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";sourceChanged["MaintenanceReservations"][0]["Revision"]=2;
        Check(Rejects([&]{ValidateTransition(start,sourceChanged);}),"immutable source identity change rejected");
        auto badRevision=start;badRevision["MaintenanceReservations"][0]["Phase"]="CancelIntent";badRevision["MaintenanceReservations"][0]["NativeIntent"]="Cancel";
        Check(Rejects([&]{ValidateTransition(start,badRevision);}),"transition requires exactly one revision increment");
        auto badPhase=start;badPhase["MaintenanceReservations"][0]["Phase"]="ReleasedUnsubmitted";badPhase["MaintenanceReservations"][0]["Revision"]=2;
        Check(Rejects([&]{ValidateTransition(start,badPhase);}),"submitted intent cannot transition to unsubmitted release");
        auto downgrade=start;downgrade["ArtifactLedgerSchema"]=2;downgrade.erase("MaintenanceReservations");
        Check(Rejects([&]{ValidateTransition(start,downgrade);}),"schema 3 ledger cannot be downgraded");
        auto added=Ledger();auto row=ReservationRow();row["InitialLedgerRevision"]=8;added["MaintenanceReservations"].push_back(row);
        Check(!Rejects([&]{ValidateTransition(Ledger(),added);}),"new row requires revision zero and captures pre-transition ledger revision");
        row["Revision"]=1;added["MaintenanceReservations"][0]=row;
        Check(Rejects([&]{ValidateTransition(Ledger(),added);}),"new row with nonzero revision rejected");
    }
}
int main()
{
    TestSchemaAndActiveIdentity();TestSchema3FailClosed();TestTransitionsAndOwnerLoss();
    std::cout<<"Production maintenance policy: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
