#include <nlohmann/json.hpp>
#include "../NanaBox/ManagedShutdownReport.h"

int main()
{
    using namespace NanaBox::ManagedShutdownReport;
    using Json = nlohmann::json;
    Json inspected{{"Version",1},{"VmId","registered"},{"RuntimeId","running"},{"Generation",std::uint64_t{7}},
        {"GrantRevision",9},{"ExpectedSequence",11},{"Sid","private"},{"Path","private"}};
    if (Available(inspected) != Json{{"Version",1},{"Status","Available"},{"RequestSent",false},
        {"VmId","registered"},{"RuntimeId","running"},{"Generation",7}}) return 1;
    if (Unknown<Json>(Unconfirmed::Availability) != Json{{"Version",1},{"Status","Unconfirmed"},{"RequestSent",false}})
        return 2;
    if (Unknown<Json>(Unconfirmed::Broker) != Json{{"Version",1},{"Status","BrokerUnavailable"},{"RequestSent",false}})
        return 3;
    inspected.erase("Generation");
    try { (void)Available(inspected); } catch (Json::exception const&) { return 0; }
    return 4;
}
