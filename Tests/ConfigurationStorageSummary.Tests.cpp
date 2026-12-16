#include "ConfigurationStorageSummary.h"
#include "NativeStorageQos.h"
#include <limits>
#include <string>
#include <vector>

struct Controller { std::string Id, Name; };
struct Device
{
    std::string Type, ControllerId, Path, PhysicalDiskIdentity;
    unsigned Location;
};
struct Config
{
    std::vector<Controller> ScsiControllers;
    std::vector<Device> ScsiDevices;
    std::uint64_t StorageIopsMaximum = 0, StorageBandwidthMaximum = 0;
};

int main()
{
    const auto read = [](Config const& config)
    {
        return NanaBox::ConfigurationStorageSummary(config, [](auto const& type) { return type; });
    };
    Config cfg{{{"A","boot"},{"B","data"}},
        {{"VirtualImage","A","secret-path","",0},{"PhysicalDevice","B","secret-device","secret-id",7}}, 1000, 10485760};
    const auto report = read(cfg);
    const auto& cards = report.at("Controllers");
    if (report.at("NativePropertiesQueried") != false || cards.size() != 2
        || cards.at(0).at("Name") != "boot" || cards.at(0).at("Slots").at(0).at("Location") != 0
        || cards.at(1).at("Slots").at(0).at("Type") != "PhysicalDevice"
        || report.at("RequestedVmWideQos").at("IopsMaximum") != 1000
        || report.at("RequestedVmWideQos").at("BandwidthMaximum") != 10485760
        || report.dump().find("secret") != std::string::npos)
        return 1;
    using Json=nlohmann::json;
    if(!NanaBox::BuildHcsStorageQos(0,0).empty())return 2;
    if(NanaBox::BuildHcsStorageQos(1000,0)!=Json{{"IopsMaximum",1000}}||
        NanaBox::BuildHcsStorageQos(0,10485760)!=Json{{"BandwidthMaximum",10485760}})return 3;
    auto max=(std::numeric_limits<std::uint64_t>::max)();
    auto qos=NanaBox::BuildHcsStorageQos(max,max);
    if(qos.size()!=2||!qos.at("BandwidthMaximum").is_number_unsigned()||
        qos.at("BandwidthMaximum").get<std::uint64_t>()!=max||qos.at("IopsMaximum").get<std::uint64_t>()!=max)return 4;
    auto rejects=[](Json const& expert)
    {
        try{NanaBox::RejectHcsStorageQosExpertSettings(expert);return false;}
        catch(std::invalid_argument const&){return true;}
    };
    for(auto const& invalid:{Json{{"storageqos",nullptr}},Json{{"STORAGEQOS",3}},
        Json{{"StorageQoS",Json::array()}},Json{{"StorageQoS",Json::object()}},
        Json{{"StorageQoS",{{"IopsMaximum",10}}}},Json{{"StorageQoS",{{"MinimumIOPS",3},{"QoSPolicyID","unsupported"}}}}})
        if(!rejects(invalid))return 5;
    if(rejects(Json{{"Chipset",{{"Foo",7}}},{"Unrelated",Json::object()}})||!rejects(Json::array()))return 6;
    const auto absent = read(Config{});
    return absent.at("RequestedVmWideQos").at("IopsMaximum").is_null()
        && absent.at("RequestedVmWideQos").at("BandwidthMaximum").is_null()
        && absent.at("Controllers").empty() ? 0 : 1;
}
