#include "../NanaBox/SerialConsoleInput.h"

#include <string>

int main()
{
    using namespace NanaBox;
    struct Key { char Value; bool Down; };
    auto isDetach = [](Key const& key) { return key.Down && key.Value == 0x1d; };
    std::string visited;
    auto visit = [&](Key const& key) {
        if (!key.Down) return true;
        if (key.Value == '!') return false;
        visited += key.Value;
        return true;
    };
    Key detach[]{{'a', true}, {'!', true}, {0x1d, true}, {'b', true}};
    if (VisitSerialInputBatch(detach, 4, isDetach, visit) != SerialInputBatchResult::Detach ||
        !visited.empty()) return 1;
    Key accepted[]{{'a', true}, {0x1d, false}, {'b', true}};
    if (VisitSerialInputBatch(accepted, 3, isDetach, visit) != SerialInputBatchResult::Accepted ||
        visited != "ab") return 2;
    Key rejected[]{{'!', true}, {'c', true}};
    if (VisitSerialInputBatch(rejected, 2, isDetach, visit) != SerialInputBatchResult::Rejected ||
        visited != "ab") return 3;
    if (VisitSerialInputBatch(accepted, 0, isDetach, visit) != SerialInputBatchResult::Accepted ||
        visited != "ab") return 4;
}
