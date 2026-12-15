// Portable: c++ -std=c++17 -Wall -Wextra -Werror -I<path to nlohmann> Tests/UefiScsiBoot.Tests.cpp -o boot-test
#include "../NanaBox/UefiScsiBoot.h"
#include <nlohmann/json.hpp>
#include <cassert>

using namespace NanaBox::UefiScsiBoot;
using Json = nlohmann::json;
static_assert(RequiredSchemaMinor({}, false) == 1);
static_assert(RequiredSchemaMinor(false, false) == 2);
static_assert(RequiredSchemaMinor(true, false) == 2);
static_assert(RequiredSchemaMinor(false, true) == 3);

int main()
{
    constexpr auto id = "59359ea4-c529-43d8-864f-b8cc05bef6a6";
    constexpr auto actualKey = "{59359EA4-C529-43D8-864F-B8CC05BEF6A6}";
    constexpr auto other = "6a7515b3-df11-40c4-aae6-eb2dcb15a52b";
    auto path = Resolve(id, 0, {actualKey, other}, {{other, 0, true}, {id, 0, true}});
    assert(path == actualKey);
    auto document = Json::object();
    Apply(document, path, false);
    Json const expected{{"BootThis", {{"DevicePath", actualKey}, {"DiskNumber", 0}, {"DeviceType", "ScsiDrive"}}},
        {"StopOnBootFailure", false}};
    assert(document == expected);

    auto noStop = Json::object();
    Apply(noStop, path, {});
    assert(noStop.at("BootThis") == expected.at("BootThis") && !noStop.contains("StopOnBootFailure"));

    auto rejects = [&](std::string_view selected, std::uint32_t lun,
        std::vector<std::string_view> const& controllers, std::vector<Slot> const& slots)
    {
        try { (void)Resolve(selected, lun, controllers, slots); }
        catch (std::invalid_argument const&) { return; }
        assert(false);
    };
    rejects(id, 1, {id}, {{id, 1, true}});
    rejects(other, 0, {id}, {{id, 0, true}});
    rejects(id, 0, {id}, {{other, 0, true}});
    rejects(id, 0, {id}, {{id, 0, false}}); // physical disk or empty DVD are ineligible
    rejects(id, 0, {id}, {{id, 0, true}, {actualKey, 0, true}});
    rejects(id, 0, {id, actualKey}, {{id, 0, true}});
    rejects(id, 0, {id}, {{"", 0, true}, {id, 0xffffffff, true}});
    rejects("00000000-0000-0000-0000-000000000000", 0, {id}, {{id, 0, true}});
}
