#include "ConfigurationStorageSummary.h"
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
    const auto absent = read(Config{});
    return absent.at("RequestedVmWideQos").at("IopsMaximum").is_null()
        && absent.at("RequestedVmWideQos").at("BandwidthMaximum").is_null()
        && absent.at("Controllers").empty() ? 0 : 1;
}
