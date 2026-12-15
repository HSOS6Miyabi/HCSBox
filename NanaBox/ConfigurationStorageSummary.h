#pragma once
#include <Mile.Json.h>
#include <utility>

namespace NanaBox
{
// Input is the validated typed parser round-trip, never provider properties.
// Deliberately omit backing paths, physical identities and observed status.
template<class Configuration, class DeviceTypeName>
nlohmann::json ConfigurationStorageSummary(Configuration const& config, DeviceTypeName typeName)
{
    using Json = nlohmann::json;
    Json controllers = Json::array();
    for (auto const& controller : config.ScsiControllers)
    {
        Json slots = Json::array();
        for (auto const& device : config.ScsiDevices)
            if (device.ControllerId == controller.Id)
                slots.push_back({{"Location", device.Location}, {"Type", typeName(device.Type)}});
        controllers.push_back({{"Id", controller.Id}, {"Name", controller.Name}, {"Slots", std::move(slots)}});
    }
    auto requested = [](auto limit) { return limit ? Json(limit) : Json(nullptr); };
    return {{"Scope", "TypedConfigurationOnly"}, {"NativePropertiesQueried", false},
        {"UnavailableReason", "RuntimeStoragePropertiesNotQueried"},
        {"Controllers", std::move(controllers)},
        {"RequestedVmWideQos", {{"IopsMaximum", requested(config.StorageIopsMaximum)},
            {"BandwidthMaximum", requested(config.StorageBandwidthMaximum)}}}};
}
}
