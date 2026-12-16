// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcsMigrationOfflineSource.h"
#include <fstream>
#include <iostream>
#include <sstream>

using namespace NanaBox::HcsMigration::OfflineSource;
using NanaBox::HcsMigration::StorageGroup::Disk;
template<class F> bool Reject(F f){try{f();}catch(std::exception const&){return true;}return false;}
int main(int argc,char** argv)
{
    unsigned checks=0,fail=0;
    auto check=[&](bool value,char const* label){++checks;if(!value){++fail;std::cerr<<"FAIL: "<<label<<'\n';}};
    auto id=[](char c){return std::string("1111111")+c+"-1111-4111-8111-111111111111";};
    auto file=[](char const* path,char const* identity){return File{path,identity,1};};
    auto const controller=id('1');
    Plan plan;
    plan.Source={id('a'),id('b'),id('c')};
    plan.Configuration=file("C:/m/managed.7b","config");
    plan.Vmgs=file("C:/m/guest.vmgs","guest");
    plan.RuntimeState=file("C:/m/state.vmrs","runtime");
    plan.ConfigurationDigest=std::string(64,'a');
    auto shared=file("C:/m/parent.vhdx","parent");
    plan.Disks.emplace(Plan::Slot{controller,0},Disk{controller,0,{file("C:/m/a.vhdx","diskA"),shared},1048576,id('d'),"VHDX"});
    plan.Disks.emplace(Plan::Slot{controller,1},Disk{controller,1,{file("C:/m/b.vhdx","diskB"),shared},1048576,id('e'),"VHDX"});
    auto binding=[](auto const& f){return Json{{"Path",f.Path},{"BackingIdentity",f.Identity}};};
    Json enrolled=Json::array({binding(plan.Vmgs),binding(plan.RuntimeState),binding(shared),
        binding(plan.Disks.at({controller,0}).Chain.front()),binding(plan.Disks.at({controller,1}).Chain.front())});
    check(!Reject([&]{RequireExactEnrolledFiles(plan,enrolled);}),"shared chain parent counted once; exact local pin inventory accepted");
    auto bad=enrolled;bad.erase(2);
    check(Reject([&]{RequireExactEnrolledFiles(plan,bad);}),"missing enrolled parent fails closed");
    bad=enrolled;bad[2]["BackingIdentity"]="raced";
    check(Reject([&]{RequireExactEnrolledFiles(plan,bad);}),"same path with replacement identity rejected");
    bad=enrolled;bad[2]["Path"]="D:/alias/parent.vhdx";
    check(Reject([&]{RequireExactEnrolledFiles(plan,bad);}),"same identity through unexpected path rejected");
    bad=enrolled;bad[1]=bad[0];
    check(Reject([&]{RequireExactEnrolledFiles(plan,bad);}),"duplicate cannot replace a missing VM state file");
    bad=enrolled;bad.push_back(binding(plan.Configuration));
    check(Reject([&]{RequireExactEnrolledFiles(plan,bad);}),"unexpected enrolled file rejected; config independently bound");
    auto alias=plan;alias.Disks.at({controller,1}).Chain[1].Path="D:/alias/parent.vhdx";
    check(Reject([&]{RequireExactEnrolledFiles(alias,enrolled);}),"source parent identity aliases cannot be represented ambiguously");
    alias=plan;alias.Vmgs.Path=alias.Configuration.Path;
    check(Reject([&]{RequireExactEnrolledFiles(alias,enrolled);}),"config/state path alias rejected even with incompatible recorded identities");
    alias=plan;alias.Disks.at({controller,1}).Chain[1].Created=2;
    check(Reject([&]{RequireExactEnrolledFiles(alias,enrolled);}),"shared parent must have one creation witness");
    alias=plan;alias.RuntimeState.Identity=alias.Vmgs.Identity;
    check(Reject([&]{RequireExactEnrolledFiles(alias,enrolled);}),"state roles cannot reuse one backing object");
    StageScope scope{id('f'),id('4'),id('5')};
    check(Reject([&]{StageExpectation(plan,{scope.Session,scope.TargetNamespace,plan.Source.Kernel});}),
        "same source and target kernel must not appear in a stage expectation");
    auto report=Observation(plan,scope);
    auto const& shape=report.at("OfflineStageExpectation");
    auto const& expected=shape.at("Members");
    check(shape.at("Version")==1&&!expected.at(3).contains("ControllerKind"),
        "canonical GUID layouts retain the exact v1 schema");
    check(shape.at("SessionId")==scope.Session&&shape.at("TargetNamespaceId")==scope.TargetNamespace&&
        shape.at("TargetKernelId")==scope.TargetKernel&&shape.at("SourceRuntimeId")==plan.Source.Runtime&&
        shape.at("SourceRuntimeScope")=="EnrolledHistorical"&&shape.at("ConfigurationSha256")==plan.ConfigurationDigest,
        "exact enrolled identities and inspected configuration digest are bound without claiming current runtime");
    check(expected.size()==7&&expected.at(0).at("Role")=="Configuration"&&expected.at(1).at("Role")=="Vmgs"&&
        expected.at(2).at("Role")=="RuntimeState"&&expected.at(0).at("BackingGroup")!=expected.at(1).at("BackingGroup")&&
        expected.at(1).at("BackingGroup")!=expected.at(2).at("BackingGroup"),"distinct singleton state and config roles");
    check(expected.at(3).at("ControllerId")==controller&&expected.at(3).at("Lun")==0&&expected.at(3).at("Depth")==0&&
        expected.at(4).at("Lun")==0&&expected.at(4).at("Depth")==1&&expected.at(5).at("Lun")==1&&
        expected.at(5).at("Depth")==0&&expected.at(6).at("Lun")==1&&expected.at(6).at("Depth")==1,
        "normalized native controller/LUN depths retained in deterministic order");
    check(expected.at(4).at("BackingGroup")==expected.at(6).at("BackingGroup")&&
        expected.at(3).at("BackingGroup")!=expected.at(5).at("BackingGroup")&&
        shape.dump().find("diskA")==std::string::npos&&shape.dump().find("parent")==std::string::npos,
        "shared parent equivalence without leaking backing identifiers or paths");

    auto grandparent=file("C:/m/base.vhdx","base");
    auto history=plan;
    history.Disks.at({controller,0}).Chain.push_back(grandparent);
    history.Disks.at({controller,1}).Chain.push_back(grandparent);
    auto largerEnrollment=enrolled;
    largerEnrollment.push_back(binding(grandparent));
    check(!Reject([&]{RequireExactEnrolledFiles(history,largerEnrollment); (void)StageExpectation(history,scope);}),
        "identical shared backing history is valid");
    auto differentDepth=history;
    auto intermediate=file("C:/m/intermediate.vhdx","intermediate");
    auto& longer=differentDepth.Disks.at({controller,1}).Chain;
    longer.insert(longer.begin()+1,intermediate);
    auto longerEnrollment=largerEnrollment;
    longerEnrollment.push_back(binding(intermediate));
    check(!Reject([&]{RequireExactEnrolledFiles(differentDepth,longerEnrollment); (void)StageExpectation(differentDepth,scope);}),
        "the same shared suffix may be reached at different depths");
    auto split=history;
    auto otherGrandparent=file("C:/m/other-base.vhdx","other-base");
    split.Disks.at({controller,1}).Chain.back()=otherGrandparent;
    auto splitEnrollment=largerEnrollment;
    splitEnrollment.push_back(binding(otherGrandparent));
    check(Reject([&]{(void)split.Describe();})&&Reject([&]{RequireExactEnrolledFiles(split,splitEnrollment);}),
        "one backing object cannot name two next parents, even when both belong to the enrollment");
    auto terminal=history;
    terminal.Disks.at({controller,1}).Chain.pop_back();
    check(Reject([&]{(void)StageExpectation(terminal,scope);}),
        "one backing object cannot be terminal in only one chain");
    terminal=history;
    terminal.Disks.at({controller,0}).Chain.pop_back();
    check(Reject([&]{(void)StageExpectation(terminal,scope);}),
        "contradictory terminal evidence is rejected in either chain order");
    check(report.at("CopyAuthorized")==false&&report.at("DestinationStartAuthorized")==false&&
        report.at("DurableWriterFence")==false&&report.at("PeerContacted")==false&&
        report.at("StorageConsistencyVerified")==false&&report.at("ForwardMigrationEligible")==false&&
        report.dump().find("C:/m/")==std::string::npos,"successful local evidence has no forward/peer authority or path leakage");
    auto renameController=[&](Plan input,std::uint32_t lun,std::string name) {
        auto node=input.Disks.extract({controller,lun});
        node.key().first=name;node.mapped().Controller=std::move(name);
        input.Disks.insert(std::move(node));
        return input;
    };
    auto const legacy=std::string(DefaultStageSymbolicController);
    auto mixed=renameController(plan,0,legacy);
    auto mixedShape=StageExpectation(mixed,scope);
    auto const& mixedRows=mixedShape.at("Members");
    check(mixedShape.at("Version")==2&&mixedRows.at(3).at("ControllerId")==controller&&
        !mixedRows.at(3).contains("ControllerKind")&&mixedRows.at(5).at("ControllerId")==legacy&&
        mixedRows.at(5).at("ControllerKind")=="HcsSymbolic"&&mixedRows.at(6).at("Depth")==1&&
        mixedRows.at(4).at("BackingGroup")==mixedRows.at(6).at("BackingGroup"),
        "mixed v2 preserves native controller bytes, LUN/depth, and shared ancestry");
    auto legacyOnly=renameController(mixed,1,legacy);
    auto legacyShape=StageExpectation(legacyOnly,scope);
    check(legacyShape.at("Version")==2&&legacyShape.at("Members").at(3).at("ControllerId")=="NanaBox Scsi Controller",
        "ordinary legacy symbolic controller needs no GUID mapping");
    for(auto const& name:{"nanabox scsi controller","NanaBox Scsi Controller ","scsi0",
        "{1111111a-1111-4111-8111-111111111111}","1111111A-1111-4111-8111-111111111111"})
        check(Reject([&]{StageExpectation(renameController(plan,0,name),scope);}),
            "unsupported controller spellings cannot produce a stage expectation");
    if(argc!=2)return 2;
    std::ifstream source(argv[1]);
    std::ostringstream text;text<<source.rdbuf();
    auto code=text.str();
    check(!code.empty()&&code.find("ConnectEnrolledTarget")==std::string::npos&&
        code.find("HcsStartComputeSystem")==std::string::npos&&code.find("CreateGuestService")==std::string::npos,
        "offline broker contains no peer connection, target creation, or start operation");
    auto hcs=code.find("owner.VerifyAbsent()");
    auto pins=code.find("probe.VerifyOfflinePins()");
    auto receipt=code.find("Offline::Observation(plan,{binding.SessionId,binding.TargetNamespaceId,binding.TargetKernelId})");
    check(code.find("HcsStoppedOwnership owner(config)")<code.find("LocalProbe probe(true)")&&
        code.find("RequireExactEnrolledFiles(plan,enrolled)")<hcs&&hcs<pins&&pins<receipt,
        "actual broker verifies ownership and exact enrollment and file pins before issuing observation");
    std::cout<<"Offline migration source preflight: "<<checks<<" checks, "<<fail<<" failures\n";
    return fail?1:0;
}
