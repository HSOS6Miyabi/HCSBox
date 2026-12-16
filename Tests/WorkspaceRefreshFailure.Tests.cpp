#include "../NanaBox/WorkspaceRefreshPolicy.h"

#include <string>
#include <vector>

struct Workspace
{
    std::string Path, RuntimeState, ForegroundRuntimeId, PendingAction;
    std::wstring RuntimeDiagnostic, RuntimeBuildDiagnostic;
};

int main()
{
    std::vector<Workspace> rows{
        {"known", "Running", "runtime", "Stop", L"old", L"old build"},
        {"stopped", "Stopped", "", "", L"", L"old build"},
        {"saved", "", "", "", L"", L""}};
    if (!NanaBox::WorkspaceRefresh::InvalidateRuntimeObservations(rows)) return 1;
    for (auto const& row : rows)
        if (row.RuntimeState != "Unknown" || !row.ForegroundRuntimeId.empty() ||
            !row.RuntimeDiagnostic.empty() || !row.RuntimeBuildDiagnostic.empty()) return 2;
    if (rows[0].Path != "known" || rows[0].PendingAction != "Stop" ||
        rows[1].Path != "stopped" || rows[2].Path != "saved") return 3;
    if (NanaBox::WorkspaceRefresh::InvalidateRuntimeObservations(rows)) return 4;
}
