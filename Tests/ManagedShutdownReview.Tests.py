"""Check local review expiry and the unprivileged, read-only availability route."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="managed-shutdown-review-") as folder:
    source = Path(folder) / "review.cpp"
    binary = Path(folder) / "review"
    source.write_text(r'''
#include "NanaBox/ManagedShutdownReview.h"
#include <cassert>
#include <limits>
int main()
{
    using NanaBox::ManagedShutdownReview::Fresh;
    assert(Fresh(200, 200));
    assert(Fresh(200, 60199));
    assert(!Fresh(200, 60200));
    assert(!Fresh(200, 60201));
    assert(!Fresh(200, 199));
    assert(!Fresh(200, (std::numeric_limits<std::uint64_t>::max)()));
    assert(!Fresh((std::numeric_limits<std::uint64_t>::max)(), 0));
}
''', encoding="utf-8")
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

main = (root / "NanaBox/NanaBox.cpp").read_text(encoding="utf-8-sig")
status = main.split('L"--authorized-shutdown-status"', 1)[1].split('L"--authorized-shutdown"', 1)[0]
mutate = main.split('L"--authorized-shutdown"', 1)[1].split('L"--authorized-guests"', 1)[0]
assert main.index('L"--authorized-shutdown-status"') < main.index('L"runas"')
assert status.count("InspectManagedShutdown") == 1 and "Arguments[2]" in status
assert "SubmitManagedShutdown" not in status and "ShellExecute" not in status
assert "RequestAll" not in status and ".message()" not in status and "IDYES" not in status
assert 'snapshot.at("VmId")' in status and 'snapshot.at("RuntimeId")' in status
assert 'snapshot.at("Generation")' in status
assert "RPC_S_SERVER_UNAVAILABLE" in status and "E_ACCESSDENIED" not in status
assert mutate.count("InspectManagedShutdown") == 1 and mutate.count("SubmitManagedShutdown") == 1
assert mutate.index("InspectManagedShutdown") < mutate.index("reviewedAt") < mutate.index("IDYES")
assert mutate.index("IDYES") < mutate.index("ManagedShutdownReview::Fresh") < mutate.index("SubmitManagedShutdown(exact)")
assert mutate.index("return ERROR_TIMEOUT") < mutate.index("SubmitManagedShutdown(exact)")
assert "const exact" in mutate and ".message()" not in mutate
assert 'exact.at("RuntimeId")' in mutate and 'exact.at("Generation")' in mutate
assert "Confirm within one minute." in mutate
assert mutate.index('exact.at("RuntimeId")') < mutate.index("IDYES")
assert mutate.index('exact.at("Generation")') < mutate.index("IDYES")
print("Managed shutdown read-only route and review expiry fixtures passed")
