#include "ScsiTopology.h"
#include <iostream>
#include <stdexcept>

namespace
{
    int Cases=0;
    int Failures=0;

    void Check(bool value, char const* label)
    {
        ++Cases;
        if (!value)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }

    template<typename Action>
    void CheckInvalid(char const* label, Action&& action)
    {
        bool rejected=false;
        try { action(); }
        catch (std::invalid_argument const&) { rejected=true; }
        Check(rejected,label);
    }

    NanaBox::ScsiDeviceConfiguration Device(std::string controller, std::uint32_t location)
    {
        NanaBox::ScsiDeviceConfiguration value{};
        value.Type=NanaBox::ScsiDeviceType::VirtualDisk;
        value.ControllerId=std::move(controller);
        value.Location=location;
        return value;
    }

    NanaBox::VirtualMachineConfiguration WithControllers(std::initializer_list<std::string> ids)
    {
        NanaBox::VirtualMachineConfiguration value{};
        value.ScsiControllers.clear();
        for (auto const& id:ids) value.ScsiControllers.push_back({id,{}});
        return value;
    }

    void TestLegacyAndFixedSlots()
    {
        auto config=WithControllers({NanaBox::DefaultScsiControllerId});
        config.ScsiDevices={Device(NanaBox::DefaultScsiControllerId,4),
            Device(NanaBox::DefaultScsiControllerId,NanaBox::UnassignedScsiLocation),
            Device(NanaBox::DefaultScsiControllerId,NanaBox::UnassignedScsiLocation)};
        NanaBox::NormalizeScsiTopology(config);
        Check(config.ScsiDevices[0].Location==4,"explicit fixed slot remains unchanged");
        Check(config.ScsiDevices[1].Location==0&&config.ScsiDevices[2].Location==1,
            "unassigned slots take the lowest free locations around fixed slots");
        Check(NanaBox::RequiredScsiConfigurationVersion(config)==2,
            "nonsequential fixed slot requires configuration version two");

        auto legacy=WithControllers({NanaBox::DefaultScsiControllerId});
        legacy.ScsiDevices={Device(NanaBox::DefaultScsiControllerId,0),Device(NanaBox::DefaultScsiControllerId,1)};
        Check(NanaBox::RequiredScsiConfigurationVersion(legacy)==1,
            "legacy sequential topology remains configuration version one");
    }

    void TestSlotConflictsAndLimits()
    {
        CheckInvalid("duplicate fixed locations on one controller are rejected",[] {
            auto config=WithControllers({"controller-a"});
            config.ScsiDevices={Device("controller-a",5),Device("controller-a",5)};
            NanaBox::NormalizeScsiTopology(config);
        });

        auto independent=WithControllers({"controller-a","controller-b"});
        independent.ScsiDevices={Device("controller-a",5),Device("controller-b",5)};
        NanaBox::NormalizeScsiTopology(independent);
        Check(independent.ScsiDevices[0].Location==5&&independent.ScsiDevices[1].Location==5,
            "same LUN is available independently on separate controllers");

        auto lastSlot=WithControllers({"controller-a"});
        lastSlot.ScsiDevices={Device("controller-a",63)};
        NanaBox::NormalizeScsiTopology(lastSlot);
        Check(lastSlot.ScsiDevices[0].Location==63,"slot 63 is accepted");

        CheckInvalid("slot 64 is rejected",[] {
            auto config=WithControllers({"controller-a"});
            config.ScsiDevices={Device("controller-a",64)};
            NanaBox::NormalizeScsiTopology(config);
        });

        CheckInvalid("a full controller rejects an additional unassigned device",[] {
            auto config=WithControllers({"controller-a"});
            for (std::uint32_t slot=0;slot<64;++slot) config.ScsiDevices.push_back(Device("controller-a",slot));
            config.ScsiDevices.push_back(Device("controller-a",NanaBox::UnassignedScsiLocation));
            NanaBox::NormalizeScsiTopology(config);
        });
    }

    void TestControllerIdentifiers()
    {
        CheckInvalid("controller identifiers differing only by case are duplicates",[] {
            auto config=WithControllers({"Controller-A","controller-a"});
            NanaBox::NormalizeScsiTopology(config);
        });

        constexpr char UpperGuid[]="{AABBCCDD-EEFF-0011-2233-445566778899}";
        constexpr char LowerGuid[]="aabbccdd-eeff-0011-2233-445566778899";
        Check(NanaBox::ScsiControllerKey(UpperGuid)==LowerGuid,
            "braced uppercase GUID normalizes to lowercase unbraced key");
        CheckInvalid("braced and unbraced forms of one GUID are duplicate controllers",[] {
            auto config=WithControllers({"{AABBCCDD-EEFF-0011-2233-445566778899}",
                "aabbccdd-eeff-0011-2233-445566778899"});
            NanaBox::NormalizeScsiTopology(config);
        });

        auto config=WithControllers({UpperGuid});
        config.ScsiDevices={Device(LowerGuid,9)};
        NanaBox::NormalizeScsiTopology(config);
        Check(config.ScsiDevices[0].ControllerId==UpperGuid,
            "device GUID alias resolves to persisted controller spelling");
        Check(NanaBox::SameScsiAddress(Device(UpperGuid,9),Device(LowerGuid,9)),
            "SCSI address comparison normalizes controller GUID aliases");
        Check(NanaBox::ScsiAttachmentResourcePath(config.ScsiDevices[0])==
            std::string("VirtualMachine/Devices/Scsi/")+UpperGuid+"/Attachments/9",
            "attachment path preserves the canonical persisted controller identifier");

        CheckInvalid("more than four controllers are rejected",[] {
            auto config=WithControllers({"c0","c1","c2","c3","c4"});
            NanaBox::NormalizeScsiTopology(config);
        });
    }
}

int main()
{
    TestLegacyAndFixedSlots();
    TestSlotConflictsAndLimits();
    TestControllerIdentifiers();
    std::cout << Cases << " SCSI topology synthetic checks; " << Failures << " failed\n";
    return Failures==0?0:1;
}
