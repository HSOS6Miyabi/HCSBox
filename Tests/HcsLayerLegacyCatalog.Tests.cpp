#include <Windows.h>
#include <winrt/base.h>
#include "HcsLayerLegacyCatalog.h"
#include <iostream>
#include <stdexcept>

namespace
{
    using Json=nlohmann::json;
    using NanaBox::HcsLayers::LegacyCatalog;

    constexpr char LeaseId[]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char DiskId[]="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    constexpr char OperationId[]="cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    constexpr char NextOperationId[]="dddddddd-dddd-4ddd-8ddd-dddddddddddd";
    constexpr char OwnerId[]="eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee";
    constexpr char SecondOwnerId[]="ffffffff-ffff-4fff-8fff-ffffffffffff";
    constexpr char ParentId[]="11111111-1111-4111-8111-111111111111";
    constexpr char DiskIdentity[]="7:0123456789abcdef0123456789abcdef";
    constexpr char DirectoryIdentity[]="8:fedcba9876543210fedcba9876543210";
    constexpr char VolumePath[]=R"(\\?\Volume{01234567-89ab-cdef-0123-456789abcdef}\)";

    int Cases=0;
    int Failures=0;

    void Check(bool value, char const* label)
    {
        ++Cases;
        if (!value) { ++Failures; std::cerr << "FAIL: " << label << '\n'; }
    }

    template<typename Action>
    void CheckHr(HRESULT expected, char const* label, Action&& action)
    {
        bool correct=false;
        try { action(); correct=expected==S_OK; }
        catch (winrt::hresult_error const& error) { correct=error.code()==expected; }
        catch (...) {}
        Check(correct,label);
    }

    Json Witness(char const* layerId, char const* identity=DirectoryIdentity)
    {
        return {{"Version",1},{"LayerId",layerId},{"DirectoryIdentity",identity}};
    }

    Json Reservation()
    {
        return {{"Id",LeaseId},{"DiskId",DiskId},{"Parents",Json::array({ParentId})},
            {"Owners",Json::array({OwnerId})},{"Phase","Pending"},{"Stage","Reserved"},
            {"Operation","Initialize"},{"OperationId",OperationId},{"LastHResult",0},
            {"DiskIdentity",DiskIdentity},{"DirectoryWitness",Witness(DiskId)},
            {"HiveWitness",nullptr},{"MountPath",""},{"MountIdentity",""}};
    }

    Json Ready(Json item)
    {
        item["Phase"]="Ready";
        item["Stage"]="Initialized";
        item["HiveWitness"]=Witness(LeaseId);
        item["MountPath"]=VolumePath;
        item["MountIdentity"]=DirectoryIdentity;
        return item;
    }

    void TestIdentityAndWitnessValidation()
    {
        CheckHr(S_OK,"well-formed file identity is accepted",[] { LegacyCatalog::Identity(DiskIdentity); });
        CheckHr(S_OK,"zero volume serial with a nonzero file ID is accepted",[] {
            LegacyCatalog::Identity("0:0123456789abcdef0123456789abcdef");
        });
        for (auto const& bad : {std::string("01:0123456789abcdef0123456789abcdef"),
            std::string("7:0123456789ABCDEF0123456789abcdef"),
            std::string("18446744073709551616:0123456789abcdef0123456789abcdef"),
            std::string("7:00000000000000000000000000000000")})
            CheckHr(E_INVALIDARG,"malformed or nonpersistent file identity is rejected",[&] { LegacyCatalog::Identity(bad); });

        CheckHr(S_OK,"directory witness with matching owner identity is accepted",[] {
            LegacyCatalog::Witness(Witness(DiskId),DiskId);
        });
        CheckHr(E_INVALIDARG,"directory witness cannot be reassigned to another resource",[] {
            LegacyCatalog::Witness(Witness(LeaseId),DiskId);
        });
        CheckHr(E_INVALIDARG,"directory witness rejects extra fields",[] {
            auto value=Witness(DiskId); value["Path"]="C:\\fake"; LegacyCatalog::Witness(value,DiskId);
        });
    }

    void TestRevisionNonceAndEnrollment()
    {
        LegacyCatalog catalog;
        auto item=Reservation();
        catalog.PublishRecord(item,0);
        Check(catalog.Snapshot().at("Revision")==1,"initial reservation advances revision");
        Check(catalog.Find(LeaseId).at("OperationId")==OperationId,"published operation nonce is discoverable");

        CheckHr(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"stale catalog revision is rejected",[&] {
            catalog.PublishRecord(item,0);
        });
        auto wrongNonce=item; wrongNonce["Phase"]="Uncertain"; wrongNonce["LastHResult"]=0x80070005;
        CheckHr(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),"operation nonce mismatch is rejected",[&] {
            catalog.PublishRecord(wrongNonce,1,NextOperationId);
        });

        auto changedDisk=item; changedDisk["DiskIdentity"]="9:0123456789abcdef0123456789abcdef";
        CheckHr(E_ACCESSDENIED,"enrolled disk identity is immutable",[&] {
            catalog.PublishRecord(changedDisk,1,OperationId);
        });
        auto changedParents=item; changedParents["Parents"]=Json::array({SecondOwnerId});
        CheckHr(E_ACCESSDENIED,"enrolled parent list is immutable",[&] {
            catalog.PublishRecord(changedParents,1,OperationId);
        });

        auto ready=Ready(item);
        catalog.PublishRecord(ready,1,OperationId);
        Check(catalog.Snapshot().at("Revision")==2&&catalog.Find(LeaseId).at("Phase")=="Ready",
            "same operation nonce can publish initialization evidence");
        ready["Owners"].push_back(SecondOwnerId);
        catalog.PublishRecord(ready,2,OperationId);
        Check(catalog.Find(LeaseId).at("Owners").size()==2,"ready lease refcount can add another distinct owner");

        auto duplicateOwner=ready; duplicateOwner["Owners"].push_back(SecondOwnerId);
        CheckHr(E_INVALIDARG,"duplicate owner reference is rejected",[&] {
            LegacyCatalog::Validate({{"Version",1},{"Revision",3},{"Leases",Json::array({duplicateOwner})}});
        });
    }

    void TestDiskExclusionAndRelease()
    {
        LegacyCatalog catalog;
        auto item=Reservation();
        catalog.PublishRecord(item,0);
        CheckHr(HRESULT_FROM_WIN32(ERROR_BUSY),"active lease retains its enrolled scratch disk",[&] {
            catalog.RequireUnreferenced(DiskId,true);
        });
        CheckHr(HRESULT_FROM_WIN32(ERROR_BUSY),"active lease retains its read-only antecedent",[&] {
            catalog.RequireUnreferenced(ParentId,false);
        });

        auto other=item; other["Id"]=SecondOwnerId; other["OperationId"]=NextOperationId;
        auto next=catalog.Snapshot(); next["Leases"].push_back(other);
        CheckHr(E_INVALIDARG,"two active leases cannot enroll one scratch disk",[&] {
            LegacyCatalog::Validate(next);
        });

        auto released=Ready(item);
        released["Phase"]="Released"; released["Stage"]="Detached"; released["Operation"]="Release";
        released["OperationId"]=NextOperationId; released["Owners"]=Json::array();
        catalog.PublishRecord(released,1,OperationId);
        CheckHr(S_OK,"detached released lease no longer retains its disk",[&] {
            catalog.RequireUnreferenced(DiskId,true);
        });
        Check(catalog.Snapshot().at("Revision")==2,"release publication advances revision");
    }

    void TestRevisionOverflowAndMountPath()
    {
        CheckHr(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW),"revision overflow is rejected",[] {
            LegacyCatalog catalog({{"Version",1},{"Revision",UINT64_MAX},{"Leases",Json::array()}});
            catalog.PublishRecord(Reservation(),UINT64_MAX);
        });

        auto badPath=Ready(Reservation()); badPath["MountPath"]="C:\\scratch\\disk";
        CheckHr(E_INVALIDARG,"mount witness must use the expected volume GUID path form",[&] {
            LegacyCatalog::Validate({{"Version",1},{"Revision",0},{"Leases",Json::array({badPath})}});
        });

        auto badIdentity=Ready(Reservation()); badIdentity["MountIdentity"]="7:00000000000000000000000000000000";
        CheckHr(E_INVALIDARG,"mounted volume identity must be nonzero and canonical",[&] {
            LegacyCatalog::Validate({{"Version",1},{"Revision",0},{"Leases",Json::array({badIdentity})}});
        });
    }
}

int main()
{
    TestIdentityAndWitnessValidation();
    TestRevisionNonceAndEnrollment();
    TestDiskExclusionAndRelease();
    TestRevisionOverflowAndMountPath();
    std::cout << Cases << " LegacyCatalog production-helper checks; " << Failures << " failed\n";
    return Failures==0?0:1;
}
