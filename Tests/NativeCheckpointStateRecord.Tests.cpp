#include "../NanaBox/NativeCheckpointStateCapability.h"

int main()
{
    using namespace NanaBox;
    using Json=nlohmann::json;
    using State=NativeCheckpointStateRecord;
    struct Configuration {std::string GuestStateFile, RuntimeStateFile, SaveStateFile;};
    auto witness=NativeCheckpointStateCaptureWitness(Configuration{"guest","","ram"});
    Json raw{{"StateCapture",witness}};
    if(InspectNativeCheckpointStateRecord(raw)!=State::Recorded ||
        ReadNativeCheckpointDisplayStateRecord(raw)!=State::Recorded)return 1;
    if(InspectNativeCheckpointStateRecord(Json::object())!=State::Unknown ||
        ReadNativeCheckpointDisplayStateRecord(Json::object())!=State::Unknown)return 2;
    if(InspectNativeCheckpointStateRecord(Json{{"StateCapture",nullptr}})!=State::Malformed)return 3;
    auto missing=raw;missing["StateCapture"].erase("MemoryState");
    if(InspectNativeCheckpointStateRecord(missing)!=State::Malformed)return 4;
    auto extra=raw;extra["StateCapture"]["Unexpected"]=true;
    if(InspectNativeCheckpointStateRecord(extra)!=State::Malformed)return 5;
    auto version=raw;version["StateCapture"]["Version"]=1.0;
    if(InspectNativeCheckpointStateRecord(version)!=State::Malformed)return 6;
    auto invalid=raw;invalid["StateCapture"]["RuntimeState"]="Absent";invalid["StateCaptureStatus"]="Recorded";
    if(ReadNativeCheckpointDisplayStateRecord(invalid)!=State::Malformed)return 7;
    if(ReadNativeCheckpointDisplayStateRecord(Json{{"StateCaptureStatus","Malformed"}})!=State::Malformed ||
        ReadNativeCheckpointDisplayStateRecord(Json{{"StateCaptureStatus","Recorded"}})!=State::Recorded ||
        ReadNativeCheckpointDisplayStateRecord(Json{{"StateCaptureStatus",7}})!=State::Unknown)return 8;
    // Listing approval must not stand in for exact saved-configuration evidence.
    try {RequireNativeCheckpointStateCaptureWitness(witness,Configuration{});}
    catch(std::invalid_argument const&){return 0;}
    return 9;
}
