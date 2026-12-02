// Public classification fixture. OS-free; never opens files/devices or HCS.
#include <Mile.Json.h>
#include "HcsLayerVmReferenceClassification.h"
#include <iostream>
#include <stdexcept>
#include <vector>
using Json = nlohmann::json;
using namespace NanaBox::HcsLayers::VmReferences;
int main()
{
    int checks = 0;
    auto require = [&](bool value) { ++checks; if (!value) throw std::runtime_error("classification assertion failed"); };
    auto collect = [&](Json const& document)
    { std::vector<Reference> calls; Visit(document, [&](Reference const& ref) { calls.push_back(ref); }); return calls; };
    auto pci = R"(\\?\PCI#VEN_10DE&DEV_0001#device#{00000000-0000-0000-0000-000000000001})";
    auto storage = R"(C:\ProgramData\NanaBox.HcsLayers\owned\scratch.vhdx)";
    Json native;
    native["VirtualMachine"]["Devices"]["VirtualPci"]["adapter"]["Functions"] = Json::array({{{"DeviceInstancePath", pci}}});
    require(collect(native).empty());
    Json typed; typed["VirtualPci"]["adapter"]["Functions"] = Json::array({{{"DeviceInstancePath", pci}}});
    require(collect(typed).empty());
    auto live = Json{{"ResourcePath", "VirtualMachine/Devices/VirtualPci/adapter"},
        {"Settings", {{"Functions", Json::array({{{"DeviceInstancePath", pci}}})}}}};
    require(collect(live).empty());
    Json gpu; gpu["Gpu"]["SelectedDevices"] = Json::array();
    gpu["Gpu"]["SelectedDevices"].push_back(pci);
    gpu["Gpu"]["SelectedDevices"].push_back(Json{{"DeviceInterface", pci}, {"PartitionId", 1}});
    require(collect(gpu).empty());
    Json assignment; assignment["VirtualMachine"]["ComputeTopology"]["Gpu"]["AssignmentRequest"][pci] = 1;
    require(collect(assignment).empty());
    // A real filesystem field next to hardware metadata must still dispatch.
    native["VirtualMachine"]["Devices"]["VirtualPci"]["adapter"]["Functions"][0]["HostPath"] = storage;
    auto calls = collect(native); require(calls.size() == 1 && calls[0].Key == "hostpath" && calls[0].Text == storage);
    Json scsi;
    scsi["VirtualMachine"]["Devices"]["Scsi"]["controller"]["Attachments"]["0"] = {{"Type", "VirtualDisk"}, {"Path", storage}};
    calls = collect(scsi); require(calls.size() == 1 && calls[0].VirtualDisk && calls[0].Text == storage);
    // Same field spelling is NOT an all-purpose filesystem bypass elsewhere.
    calls = collect(Json{{"Storage", {{"DeviceInstancePath", storage}}}});
    require(calls.size() == 1 && calls[0].Text == storage);
    auto fakeEnvelope = Json{{"ResourcePath", "VirtualMachine/Devices/Scsi/controller"},
        {"Settings", {{"Functions", Json::array({{{"DeviceInstancePath", storage}}})}}}};
    require(collect(fakeEnvelope).size() == 1);
    calls = collect(Json{{"Gpu", {{"SelectedDevices", Json::array({{{"HostPath", storage}}})}}}});
    require(calls.size() == 1 && calls[0].Key == "hostpath");
    int filesystemEffects = 0; bool blocked = false;
    try { Visit(scsi, [&](Reference const& ref) { ++filesystemEffects; if (ref.Text == storage) throw std::runtime_error("managed storage blocked"); }); }
    catch (std::runtime_error const&) { blocked = true; }
    require(filesystemEffects == 1 && blocked);
    filesystemEffects = 0;
    Visit(typed, [&](Reference const&) { ++filesystemEffects; }); require(filesystemEffects == 0);
    Visit(gpu, [&](Reference const&) { ++filesystemEffects; }); require(filesystemEffects == 0);
    // Arbitrary nesting named VirtualPci is not the actual native/typed schema.
    Json bogus;
    bogus["Storage"]["VirtualPci"]["adapter"]["Functions"] = Json::array({{{"DeviceInstancePath", storage}}});
    require(collect(bogus).size() == 1);
    std::cout << checks << " checks, 0 failures\n";
}
