#pragma once

#include <cstdint>
#include <string>

namespace NanaBox::ManagedShutdownReport
{
    enum class Unconfirmed { Availability, Broker };

    template<typename Json>
    Json Available(Json const& inspected)
    {
        return Json{{"Version",1},{"Status","Available"},{"RequestSent",false},
            {"VmId",inspected.at("VmId").template get<std::string>()},
            {"RuntimeId",inspected.at("RuntimeId").template get<std::string>()},
            {"Generation",inspected.at("Generation").template get<std::uint64_t>()}};
    }

    template<typename Json>
    Json Unknown(Unconfirmed reason)
    {
        return Json{{"Version",1},{"Status",reason == Unconfirmed::Broker ?
            "BrokerUnavailable" : "Unconfirmed"},{"RequestSent",false}};
    }
}
