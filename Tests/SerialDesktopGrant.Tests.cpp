#include <nlohmann/json.hpp>
#include "../NanaBox/SerialDesktopGrant.h"

int main()
{
    using namespace NanaBox::SerialDesktopGrant;
    using Json = nlohmann::json;
    Json stopped{{"Phase","Stopped"},{"ProcessId",0},{"PendingAction",""},{"Policy",{{"StartAction","Always"}}}};
    auto unchanged = stopped;
    if (Decide(stopped,"Caller",true) != Decision::Set ||
        Decide(stopped,"Caller",false) != Decision::Keep || stopped != unchanged) return 1;
    stopped["SerialDesktopSid"] = "Caller";
    if (Decide(stopped,"Caller",true) != Decision::Keep ||
        Decide(stopped,"Caller",false) != Decision::Clear) return 2;
    if (Decide(stopped,"Other",true) != Decision::OtherAccount ||
        Decide(stopped,"Other",false) != Decision::OtherAccount ||
        Decide(stopped,"",true) != Decision::OtherAccount) return 3;
    auto busy = stopped; busy["Phase"] = "Starting";
    if (Decide(busy,"Caller",false) != Decision::Busy) return 4;
    busy = stopped; busy["ProcessId"] = 42;
    if (Decide(busy,"Caller",false) != Decision::Busy) return 5;
    busy = stopped; busy["ProcessId"] = 0.0;
    if (Decide(busy,"Caller",false) != Decision::Busy) return 6;
    busy = stopped; busy["PendingAction"] = "Start";
    if (Decide(busy,"Caller",false) != Decision::Busy) return 7;
    busy = stopped; busy.erase("Phase");
    try { (void)Decide(busy,"Caller",false); } catch (Json::exception const&) { return 0; }
    return 8;
}
