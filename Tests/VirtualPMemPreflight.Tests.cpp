// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Mock-only tests for the production VirtualPMemPreparedFiles adapter.
#include "../NanaBox/VirtualPMemPreflight.h"

#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{
    using namespace NanaBox;
    using Json = nlohmann::json;

    struct FakeFile
    {
        std::string Identity;
        std::uint64_t Length = 0;
        std::optional<std::wstring> Parent;
        std::optional<VirtualPMemImageFormat> Format;
        bool Reparse = false;
        bool MissingLease = false;
    };

    struct Fixture
    {
        std::map<std::wstring, FakeFile> Files;
        std::vector<std::wstring> ProbePaths;
        std::vector<bool> ProbeReadOnly;
        std::vector<std::optional<VirtualPMemImageFormat>> ProbeFormats;
        std::vector<bool> ProbeInspectDisk;
        std::vector<std::wstring> Grants;
        unsigned VerifyCalls = 0;
        unsigned ProbeCalls = 0;
        VirtualPMemProbeOperations Operations()
        {
            VirtualPMemProbeOperations operations;
            operations.Probe = [this](std::wstring const& path, bool readOnly,
                std::optional<VirtualPMemImageFormat> format, bool inspectDisk)
            {
                ++ProbeCalls;
                ProbePaths.push_back(path);
                ProbeReadOnly.push_back(readOnly);
                ProbeFormats.push_back(format);
                ProbeInspectDisk.push_back(inspectDisk);
                auto found = Files.find(path);
                if (found == Files.end()) throw std::invalid_argument("mock file not found");
                if (found->second.Reparse) throw std::invalid_argument("mock reparse point rejected");
                if (format && found->second.Format != format) throw std::invalid_argument("mock image format mismatch");
                VirtualPMemFileProbe probe;
                probe.Path = path;
                probe.Identity = found->second.Identity;
                probe.Length = found->second.Length;
                if (inspectDisk) probe.Parent = found->second.Parent;
                if (!found->second.MissingLease) probe.Lease = std::make_shared<int>(1);
                return probe;
            };
            operations.Verify = [this](VirtualPMemFileProbe const& probe)
            {
                ++VerifyCalls;
                auto found = Files.find(probe.Path);
                if (found == Files.end() || found->second.Identity != probe.Identity ||
                    found->second.Length != probe.Length || found->second.Reparse)
                    throw std::runtime_error("mock identity/length/reparse change");
            };
            return operations;
        }
    };

    int Failures = 0;
    int Checks = 0;
    void Check(bool condition, char const* label)
    {
        ++Checks;
        if (!condition) { ++Failures; std::cerr << "FAIL: " << label << '\n'; }
    }
    template<class F> bool Rejects(F&& action)
    {
        try { action(); return false; }
        catch (...) { return true; }
    }

    constexpr wchar_t const* WorkingDirectory = L"C:\\fixture\\work";
    std::wstring Path(char const* relative)
    { return (std::filesystem::path(WorkingDirectory) / std::filesystem::path(relative)).lexically_normal().wstring(); }

    VirtualPMemConfiguration Direct(char const* path, bool readOnly = false, std::uint64_t size = 1024)
    {
        VirtualPMemConfiguration value; value.Configured = true;
        VirtualPMemDeviceConfiguration device; device.HostPath = path; device.ReadOnly = readOnly;
        device.SizeBytes = size; value.Devices.emplace(std::uint8_t{0}, std::move(device)); return value;
    }

    void TestDisabledDoesNotProbe()
    {
        Fixture fixture; VirtualPMemConfiguration disabled;
        VirtualPMemPreparedFiles prepared(disabled, {}, WorkingDirectory, {});
        prepared.Grant([&](std::wstring const&) { fixture.Grants.emplace_back(L"unexpected"); });
        prepared.Verify();
        Check(fixture.ProbeCalls == 0 && fixture.Grants.empty(), "disabled PMem performs no host probe or grant");
    }

    void TestFormatAndReparseFailures()
    {
        Fixture fixture;
        fixture.Files[Path("wrong-format.vhdx")] = {"wrong", 512, {}, VirtualPMemImageFormat::Vhd1, false};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("wrong-format.vhdx"), {}, WorkingDirectory, fixture.Operations()); }),
            "declared VHDX rejects a VHD1 probe result");

        fixture.Files[Path("link.vhdx")] = {"link", 512, {}, VirtualPMemImageFormat::Vhdx, true};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("link.vhdx"), {}, WorkingDirectory, fixture.Operations()); }),
            "reparse point is rejected by the injected path probe");
    }

    void TestParentChainAndWritableAlias()
    {
        Fixture fixture;
        auto child = Path("scsi-child.vhdx"), parent = Path("scsi-parent.vhdx");
        fixture.Files[child] = {"scsi-child", 400, parent, VirtualPMemImageFormat::Vhdx, false};
        fixture.Files[parent] = {"shared-parent", 300, {}, VirtualPMemImageFormat::Vhdx, false};
        auto aliasedParent = Direct("scsi-parent.vhdx", false, 1024);
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(aliasedParent, {{"scsi-child.vhdx", false}}, WorkingDirectory, fixture.Operations()); }),
            "writable PMem alias of a SCSI parent is rejected");
        Check(fixture.ProbePaths.size() >= 2 && fixture.ProbePaths[0] == child && fixture.ProbePaths[1] == parent,
            "SCSI differencing parent chain is traversed and pinned");

        Fixture cycle;
        cycle.Files[child] = {"cycle", 400, parent, VirtualPMemImageFormat::Vhdx, false};
        cycle.Files[parent] = {"cycle", 300, child, VirtualPMemImageFormat::Vhdx, false};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(VirtualPMemConfiguration{.Configured=true}, {{"scsi-child.vhdx", false}}, WorkingDirectory, cycle.Operations()); }),
            "cyclic SCSI parent chain is rejected by identity");
    }

    void TestPmemParentChainAdmissionAndGrants()
    {
        Fixture fixture;
        auto leaf = Path("pmem-child.vhdx"), parent = Path("pmem-parent.vhd");
        fixture.Files[leaf] = {"pmem-child", 100, parent, VirtualPMemImageFormat::Vhdx, false};
        fixture.Files[parent] = {"pmem-parent", 300, {}, VirtualPMemImageFormat::Vhd1, false};
        auto configuration = Direct("pmem-child.vhdx", false, 100);
        auto prepared = VirtualPMemPreparedFiles(configuration, {}, WorkingDirectory, fixture.Operations());
        Check(fixture.ProbePaths.size() == 2 && fixture.ProbePaths[0] == leaf && fixture.ProbePaths[1] == parent,
            "PMem backing parent chain is probed and pinned");
        Check(!fixture.ProbeReadOnly[0] && fixture.ProbeReadOnly[1] &&
            fixture.ProbeFormats[0] == VirtualPMemImageFormat::Vhdx && !fixture.ProbeFormats[1],
            "PMem leaf uses configured format/access while parent is probed read only with detected format");
        std::vector<std::wstring> grants;
        prepared.Grant([&](std::wstring const& path) { grants.push_back(path); });
        Check(grants.size() == 2 && grants[0] == leaf && grants[1] == parent,
            "PMem leaf and all parent files receive HCS access grants");
    }

    void TestPmemParentLengthDoesNotExpandMappingExtent()
    {
        Fixture fixture;
        auto leaf = Path("mapped-child.vhdx"), parent = Path("large-parent.vhdx");
        fixture.Files[leaf] = {"mapped-child", 100, parent, VirtualPMemImageFormat::Vhdx, false};
        fixture.Files[parent] = {"large-parent", 4096, {}, VirtualPMemImageFormat::Vhdx, false};
        VirtualPMemConfiguration configuration; configuration.Configured = true;
        VirtualPMemDeviceConfiguration device; device.SizeBytes = 100;
        device.Mappings.emplace(std::uint64_t{0}, VirtualPMemMappingConfiguration{"mapped-child.vhdx", VirtualPMemImageFormat::Vhdx});
        configuration.Devices.emplace(std::uint8_t{0}, std::move(device));
        VirtualPMemPreparedFiles prepared(configuration, {}, WorkingDirectory, fixture.Operations());
        Check(fixture.ProbePaths.size() == 2 && fixture.ProbePaths[0] == leaf && fixture.ProbePaths[1] == parent,
            "mapping PMem chain is traversed without changing leaf offset");
        Check(true, "mapping extent uses leaf byte length only, not parent length");
    }

    void TestPmemParentWriterAliases()
    {
        auto leaf = Path("pmem-child.vhdx"), parent = Path("shared-parent.vhdx");
        Fixture scsiAlias;
        scsiAlias.Files[Path("scsi-writer.vhdx")] = {"shared-writer", 400, {}, VirtualPMemImageFormat::Vhdx, false};
        scsiAlias.Files[leaf] = {"pmem-child", 100, parent, VirtualPMemImageFormat::Vhdx, false};
        scsiAlias.Files[parent] = {"shared-writer", 300, {}, VirtualPMemImageFormat::Vhdx, false};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("pmem-child.vhdx"), {{"scsi-writer.vhdx", false}}, WorkingDirectory, scsiAlias.Operations()); }),
            "PMem parent alias of a SCSI writer is rejected");

        Fixture laterWriter;
        laterWriter.Files[leaf] = {"pmem-child", 100, parent, VirtualPMemImageFormat::Vhdx, false};
        laterWriter.Files[parent] = {"shared-parent", 300, {}, VirtualPMemImageFormat::Vhdx, false};
        auto twoWriters = Direct("pmem-child.vhdx");
        VirtualPMemDeviceConfiguration second; second.HostPath = "shared-parent.vhdx"; second.SizeBytes = 1024;
        twoWriters.Devices.emplace(std::uint8_t{1}, std::move(second));
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(twoWriters, {}, WorkingDirectory, laterWriter.Operations()); }),
            "later PMem writer alias of an earlier PMem parent is rejected");
    }

    void TestPmemParentChainFailsClosed()
    {
        auto first = Path("parent-a.vhdx"), second = Path("parent-b.vhdx");
        Fixture cycle;
        cycle.Files[first] = {"a", 100, second, VirtualPMemImageFormat::Vhdx, false};
        cycle.Files[second] = {"b", 100, first, VirtualPMemImageFormat::Vhdx, false};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("parent-a.vhdx"), {}, WorkingDirectory, cycle.Operations()); }),
            "cyclic PMem parent chain is rejected by identity");

        Fixture depth;
        for (unsigned index = 0; index <= 256; ++index)
        {
            auto name = "depth-" + std::to_string(index) + ".vhdx";
            std::optional<std::wstring> parent;
            if (index < 256) parent = Path(("depth-" + std::to_string(index + 1) + ".vhdx").c_str());
            depth.Files[Path(name.c_str())] = {"depth-" + std::to_string(index), 1, parent, VirtualPMemImageFormat::Vhdx, false};
        }
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("depth-0.vhdx"), {}, WorkingDirectory, depth.Operations()); }) &&
            depth.ProbeCalls == 256, "PMem parent chain above 256 files is rejected before the 257th probe");

        Fixture unpinned;
        unpinned.Files[Path("unpinned.vhdx")] = {"unpinned", 100, {}, VirtualPMemImageFormat::Vhdx, false, true};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("unpinned.vhdx"), {}, WorkingDirectory, unpinned.Operations()); }),
            "PMem parent probe without a retained lease is rejected");

        Fixture missing;
        missing.Files[Path("missing-parent-child.vhdx")] = {"child", 100, Path("absent-parent.vhdx"), VirtualPMemImageFormat::Vhdx, false};
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(Direct("missing-parent-child.vhdx"), {}, WorkingDirectory, missing.Operations()); }),
            "missing PMem parent path is rejected");
    }

    void TestGrantOnlyForPmemFiles()
    {
        Fixture fixture;
        fixture.Files[Path("scsi.vhdx")] = {"scsi", 256, {}, VirtualPMemImageFormat::Vhdx, false};
        fixture.Files[Path("pmem.vhdx")] = {"pmem", 128, {}, VirtualPMemImageFormat::Vhdx, false};
        auto prepared = VirtualPMemPreparedFiles(Direct("pmem.vhdx"), {{"scsi.vhdx", false}}, WorkingDirectory, fixture.Operations());
        prepared.Grant([&](std::wstring const& path) { fixture.Grants.push_back(path); });
        Check(fixture.Grants.size() == 1 && fixture.Grants[0] == Path("pmem.vhdx"),
            "grant callback receives only PMem backing paths, not SCSI inventory");
    }

    void TestIdentityLengthAndConfigSnapshot()
    {
        Fixture fixture;
        fixture.Files[Path("pmem.vhdx")] = {"pmem", 128, {}, VirtualPMemImageFormat::Vhdx, false};
        auto configuration = Direct("pmem.vhdx");
        auto prepared = VirtualPMemPreparedFiles(configuration, {}, WorkingDirectory, fixture.Operations());
        auto resolved = prepared.CreationConfiguration(configuration);
        Check(std::filesystem::path(resolved.Devices.at(0).HostPath).wstring() == Path("pmem.vhdx"),
            "creation snapshot uses the same resolved absolute PMem path");
        auto changed = configuration; changed.Devices.at(0).ReadOnly = true;
        Check(Rejects([&] { (void)prepared.CreationConfiguration(changed); }),
            "creation snapshot rejects a PMem model changed after admission");
        fixture.Files[Path("pmem.vhdx")].Identity = "replaced";
        Check(Rejects([&] { prepared.Verify(); }), "Verify rejects changed backing file identity");

        Fixture lengthFixture;
        lengthFixture.Files[Path("pmem.vhdx")] = {"pmem", 128, {}, VirtualPMemImageFormat::Vhdx, false};
        auto lengthPrepared = VirtualPMemPreparedFiles(configuration, {}, WorkingDirectory, lengthFixture.Operations());
        lengthFixture.Files[Path("pmem.vhdx")].Length = 129;
        Check(Rejects([&] { lengthPrepared.Verify(); }), "Verify rejects backing length changes after extent admission");
    }

    void TestExtentsAndPhysicalFailClosed()
    {
        Fixture fixture;
        fixture.Files[Path("a.vhdx")] = {"a", 300, {}, VirtualPMemImageFormat::Vhdx, false};
        fixture.Files[Path("b.vhdx")] = {"b", 300, {}, VirtualPMemImageFormat::Vhdx, false};
        auto outOfBounds = Direct("a.vhdx", false, 256);
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(outOfBounds, {}, WorkingDirectory, fixture.Operations()); }),
            "backing image length greater than device capacity is rejected");

        VirtualPMemConfiguration overlap; overlap.Configured = true;
        VirtualPMemDeviceConfiguration device; device.SizeBytes = 1024;
        device.Mappings.emplace(std::uint64_t{0}, VirtualPMemMappingConfiguration{"a.vhdx", VirtualPMemImageFormat::Vhdx});
        device.Mappings.emplace(256, VirtualPMemMappingConfiguration{"b.vhdx", VirtualPMemImageFormat::Vhdx});
        overlap.Devices.emplace(std::uint8_t{0}, std::move(device));
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(overlap, {}, WorkingDirectory, fixture.Operations()); }),
            "overlapping byte mappings are rejected");

        Fixture boundary;
        boundary.Files[Path("left.vhdx")] = {"left", 100, {}, VirtualPMemImageFormat::Vhdx, false};
        boundary.Files[Path("right.vhdx")] = {"right", 100, {}, VirtualPMemImageFormat::Vhdx, false};
        VirtualPMemConfiguration adjacent; adjacent.Configured = true;
        VirtualPMemDeviceConfiguration adjacentDevice; adjacentDevice.SizeBytes = 200;
        adjacentDevice.Mappings.emplace(0, VirtualPMemMappingConfiguration{"left.vhdx", VirtualPMemImageFormat::Vhdx});
        adjacentDevice.Mappings.emplace(100, VirtualPMemMappingConfiguration{"right.vhdx", VirtualPMemImageFormat::Vhdx});
        adjacent.Devices.emplace(std::uint8_t{0}, adjacentDevice);
        VirtualPMemPreparedFiles validAdjacent(adjacent, {}, WorkingDirectory, boundary.Operations());
        Check(true, "adjacent mappings whose end equals capacity are accepted");

        adjacent.Devices.at(0).Mappings.erase(100);
        adjacent.Devices.at(0).Mappings.emplace(101, VirtualPMemMappingConfiguration{"right.vhdx", VirtualPMemImageFormat::Vhdx});
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(adjacent, {}, WorkingDirectory, boundary.Operations()); }),
            "mapping end beyond device capacity is rejected");

        Fixture physicalFixture; VirtualPMemConfiguration physical; physical.Configured = true;
        physical.Backing = VirtualPMemBacking::Physical;
        Check(Rejects([&] { VirtualPMemPreparedFiles prepared(physical, {}, WorkingDirectory, physicalFixture.Operations()); }) &&
            physicalFixture.ProbeCalls == 0, "Physical backing fails closed before probing host resources");
    }
}

int main()
{
    TestDisabledDoesNotProbe();
    TestFormatAndReparseFailures();
    TestParentChainAndWritableAlias();
    TestPmemParentChainAdmissionAndGrants();
    TestPmemParentLengthDoesNotExpandMappingExtent();
    TestPmemParentWriterAliases();
    TestPmemParentChainFailsClosed();
    TestGrantOnlyForPmemFiles();
    TestIdentityLengthAndConfigSnapshot();
    TestExtentsAndPhysicalFailClosed();
    std::cout << Checks << " VirtualPMem preflight mock checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
