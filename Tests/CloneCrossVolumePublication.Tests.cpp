#include <winrt/base.h>
#include "CheckpointArtifactConfiguration.h"
#include "CheckpointArtifactCreationOwner.h"
#include <iostream>

namespace
{
    using Json = nlohmann::json;
    constexpr char Operation[] = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char Source[] = "C:\\fixture\\source.7b";
    constexpr char Target[] = "G:\\fixture\\clone.7b";
    constexpr char Id0[] = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    constexpr char Id1[] = "dddddddd-dddd-4ddd-8ddd-dddddddddddd";
    constexpr char PartialId[] = "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee";
    constexpr char Identity0[] = "1:0123456789abcdef0123456789abcdef";
    constexpr char Identity1[] = "1:fedcba9876543210fedcba9876543210";
    constexpr char PartialIdentity[] = "1:11111111222222223333333344444444";
    constexpr char SourceDisk0[] = "C:\\fixture\\source\\root.vhdx";
    constexpr char SourceDisk1[] = "D:\\fixture\\source\\data.vhdx";
    constexpr char OutputDisk0[] = "E:\\fixture\\clone\\root.vhdx";
    constexpr char OutputDisk1[] = "F:\\fixture\\clone\\data.vhdx";
    constexpr char PartialOutput[] = "F:\\fixture\\clone\\partial.vhdx";
    int Checks = 0, Failures = 0;

    void Check(bool condition, char const* label)
    {
        ++Checks;
        if (!condition) { ++Failures; std::cerr << "FAIL: " << label << '\n'; }
    }

    Json Artifact(char const* id, char const* identity, char const* path)
    {
        return {{"Id", id}, {"BackingIdentity", identity}, {"Path", path}, {"CreationOperation", Operation},
            {"Origin", "AcknowledgedCreation"}, {"Exposure", "ClosedManaged"}, {"State", "Live"},
            {"CreationFlushed", true}, {"OwnerConfiguration", Source}};
    }

    Json Intent(char const* id, char const* artifactId, char const* path, char const* state = "Acknowledged")
    {
        return {{"Id", id}, {"ArtifactId", artifactId}, {"Target", path}, {"Operation", Operation},
            {"State", state}, {"Configuration", Source}, {"RetainUnpublishedOutput", true}};
    }

    Json Ledger()
    {
        return {{"Artifacts", Json::array({Artifact(Id0, Identity0, OutputDisk0),
                    Artifact(Id1, Identity1, OutputDisk1), Artifact(PartialId, PartialIdentity, PartialOutput)})},
            {"CreationIntents", Json::array({Intent(Id0, Id0, OutputDisk0), Intent(Id1, Id1, OutputDisk1),
                    Intent(PartialId, PartialId, PartialOutput)})}};
    }

    void TestActualCrossVolumeReferencesAndPublication()
    {
        NanaBox::VirtualMachineConfiguration source{};
        source.ScsiDevices.clear();
        for (auto const& path : {SourceDisk0, SourceDisk1})
        {
            NanaBox::ScsiDeviceConfiguration disk{};
            disk.Type = NanaBox::ScsiDeviceType::VirtualDisk;
            disk.Path = path;
            source.ScsiDevices.push_back(std::move(disk));
        }
        auto sourceBefore = source;

        auto clone = source;
        clone.Name = "Independent clone";
        clone.ScsiDevices[0].Path = OutputDisk0;
        clone.ScsiDevices[1].Path = OutputDisk1;
        auto sourceReferences = NanaBox::CheckpointConfigurationReferences(source, L"C:\\fixture");
        auto cloneReferences = NanaBox::CheckpointConfigurationReferences(clone, L"C:\\fixture");
        Check(sourceReferences.size() == 2 && cloneReferences.size() == 2,
            "source and clone each expose exactly the two configured disk references");
        Check(cloneReferences.size() == 2 &&
            winrt::to_string(cloneReferences[0].Path) == OutputDisk0 &&
            winrt::to_string(cloneReferences[1].Path) == OutputDisk1,
            "the clone configuration references output files on separate volumes");
        Check(source.ScsiDevices[0].Path == sourceBefore.ScsiDevices[0].Path &&
            source.ScsiDevices[1].Path == sourceBefore.ScsiDevices[1].Path,
            "preparing clone references leaves the source configuration unchanged");

        auto references = std::map<std::string, std::string>{{Identity0, OutputDisk0}, {Identity1, OutputDisk1}};
        auto transferred = NanaBox::PlanCheckpointCreationOwnerTransfer(Ledger(), Operation, Source, Target, references);
        Check(transferred["Artifacts"][0]["OwnerConfiguration"] == Target &&
            transferred["Artifacts"][1]["OwnerConfiguration"] == Target,
            "acknowledged outputs on separate volumes transfer to the clone owner");
        Check(transferred["CreationIntents"][0]["Configuration"] == Target &&
            transferred["CreationIntents"][1]["Configuration"] == Target,
            "matching cross-volume creation receipts transfer with their outputs");
        Check(transferred["Artifacts"][2]["OwnerConfiguration"] == Source &&
            transferred["CreationIntents"][2]["Configuration"] == Source,
            "unreferenced partial output and receipt retain their original owner");

        auto completed = NanaBox::PlanCheckpointCreationOperationCompletion(transferred, Operation);
        Check(completed["CreationIntents"][0]["State"] == "Closed" &&
            completed["CreationIntents"][1]["State"] == "Closed",
            "published cross-volume outputs close after operation completion");
        Check(completed["CreationIntents"][2]["State"] == "AcknowledgedRetained" &&
            completed["CreationIntents"][2]["RetentionReason"] == "UnpublishedCloneOutputRequiresExplicitRecovery",
            "unpublished partial output remains explicitly retained");
        Check(NanaBox::CheckpointCreationIntentReferences(completed) == std::set<std::string>{PartialIdentity},
            "completion releases published outputs while preserving the partial output identity");
    }
}

int main()
{
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    TestActualCrossVolumeReferencesAndPublication();
    std::cout << "Cross-volume clone publication helper checks=" << Checks << " failures=" << Failures << '\n';
    return Failures == 0 ? 0 : 1;
}
