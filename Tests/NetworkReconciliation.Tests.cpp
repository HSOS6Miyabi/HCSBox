#define NOMINMAX
#include "NetworkReconciliation.h"
#include "NetworkDeviceAdmission.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Adapter = NanaBox::NetworkAdapterConfiguration;

    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Adapter RetainedAdapter()
    {
        Adapter value;
        value.EndpointId = "endpoint-retained";
        value.Name = "Retained adapter";
        value.NetworkId = "private-network";
        value.MacAddressMode = "Static";
        value.MacAddress = "02-00-00-00-00-01";
        value.RetainDisconnectedDevice = true;
        value.Connected = false;
        return value;
    }

    auto PhysicalState(bool& devicePresent, bool& unverified)
    {
        return [&](Adapter const&, Adapter const& desired)
        {
            return !unverified && devicePresent == (desired.Connected || desired.RetainDisconnectedDevice);
        };
    }

    void FailedRetainedAddRetriesOnSameConfiguration()
    {
        auto previous = RetainedAdapter();
        auto desired = RetainedAdapter();
        bool devicePresent = false;
        bool unverified = false;
        unsigned removes = 0, adds = 0, errors = 0;
        auto reuse = PhysicalState(devicePresent, unverified);
        auto failed = NanaBox::ReconcileNetworkAdapters(
            std::vector<Adapter>{previous}, std::vector<Adapter>{desired},
            [&](Adapter&) { ++removes; },
            [&](Adapter&, bool logicalConnection)
            {
                ++adds;
                Check(!logicalConnection, "A disconnected retained device was attached as connected.");
                throw std::runtime_error("synthetic HCS add failure");
            },
            [&](Adapter const&, char const*) { ++errors; }, reuse);
        Check(removes == 1 && adds == 1 && errors == 1 && !devicePresent,
            "The first retained-device failure did not preserve absent physical state.");
        Check(failed.size() == 1 && failed[0].RetainDisconnectedDevice && !failed[0].Connected,
            "The failed add changed the retained device's logical configuration.");

        auto retried = NanaBox::ReconcileNetworkAdapters(
            failed, std::vector<Adapter>{desired},
            [&](Adapter&) { ++removes; },
            [&](Adapter&, bool logicalConnection)
            {
                ++adds;
                Check(!logicalConnection, "A retry changed the retained device's logical link state.");
                devicePresent = true;
            },
            [&](Adapter const&, char const*) { ++errors; }, reuse);
        Check(removes == 2 && adds == 2 && errors == 1 && devicePresent,
            "An unchanged configuration did not retry the missing retained device.");
        Check(retried.size() == 1 && retried[0].RetainDisconnectedDevice && !retried[0].Connected,
            "The successful retry changed the retained device's logical configuration.");
    }

    void VerifiedPhysicalMatchIsReused()
    {
        auto previous = RetainedAdapter();
        auto desired = RetainedAdapter();
        bool devicePresent = true;
        bool unverified = false;
        unsigned removes = 0, adds = 0;
        auto result = NanaBox::ReconcileNetworkAdapters(
            std::vector<Adapter>{previous}, std::vector<Adapter>{desired},
            [&](Adapter&) { ++removes; },
            [&](Adapter&, bool) { ++adds; },
            [](Adapter const&, char const*) {}, PhysicalState(devicePresent, unverified));
        Check(removes == 0 && adds == 0 && devicePresent,
            "A verified unchanged physical adapter was detached or recreated.");
        Check(result.size() == 1 && result[0].EndpointId == previous.EndpointId,
            "A verified unchanged adapter was not retained.");
    }

    void UnverifiedPhysicalMatchIsRebuilt()
    {
        auto previous = RetainedAdapter();
        auto desired = RetainedAdapter();
        bool devicePresent = true;
        bool unverified = true;
        unsigned removes = 0, adds = 0;
        auto result = NanaBox::ReconcileNetworkAdapters(
            std::vector<Adapter>{previous}, std::vector<Adapter>{desired},
            [&](Adapter&) { ++removes; devicePresent = false; },
            [&](Adapter&, bool logicalConnection)
            {
                ++adds;
                Check(!logicalConnection, "Rebuilding an unverified retained device changed its link state.");
                devicePresent = true;
            },
            [](Adapter const&, char const*) {}, PhysicalState(devicePresent, unverified));
        Check(removes == 1 && adds == 1 && devicePresent,
            "An unverified adapter was reused without a detach and rebuild.");
        Check(result.size() == 1 && result[0].RetainDisconnectedDevice && !result[0].Connected,
            "Rebuilding an unverified adapter changed its logical configuration.");
    }

    void HostSchemaAdmissionIsBoundedAndAuthoritative()
    {
        using Json = nlohmann::json;
        auto hostReport = [](std::uint32_t minor)
        {
            return Json{{"Properties",Json::array({Json{{"SupportedSchemaVersions",
                Json::array({Json{{"Major",2},{"Minor",minor}}})}}})}};
        };
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,hostReport(3))==3,
            "An active schema 4 document exceeded the host's schema 3 capability.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(3,hostReport(4))==3,
            "An active schema 3 document exceeded the host's schema 4 capability.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,hostReport(4))==4,
            "Matching active and host schema 4 capability was not retained.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,Json::object())==0,
            "A missing HCS capability report granted live network admission.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,Json{{"Properties",false}})==0,
            "A malformed HCS capability property granted live network admission.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,Json{{"Properties",Json::array({Json{{"SupportedSchemaVersions",
            Json::array({Json{{"Major",2},{"Minor",-1}}})}}})}})==0,
            "A negative host schema version granted live network admission.");
        Check(NanaBox::NetworkAdmissionSchemaMinor(4,Json{{"Properties",Json::array({Json{{"SupportedSchemaVersions",
            Json::array({Json{{"Major",2},{"Minor",65536}}})}}})}})==0,
            "An out-of-range host schema version granted live network admission.");
        Check(!NanaBox::SupportsNativeNetworkAdmission(NanaBox::NetworkAdmissionSchemaMinor(4,hostReport(3))) &&
            NanaBox::SupportsNativeNetworkAdmission(NanaBox::NetworkAdmissionSchemaMinor(4,hostReport(4))),
            "The host capability result did not gate the native network-admission predicate.");
    }
}

int main()
{
    try
    {
        FailedRetainedAddRetriesOnSameConfiguration();
        VerifiedPhysicalMatchIsReused();
        UnverifiedPhysicalMatchIsRebuilt();
        HostSchemaAdmissionIsBoundedAndAuthoritative();
        std::cout << "Network reconciliation and host-schema admission tests passed (4 focused cases).\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "Network reconciliation test failed: " << error.what() << '\n';
        return 1;
    }
}
