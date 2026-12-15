"""Source regression: the product must not link or dispatch detached update effects."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
routing = (ROOT / "GuestTool/WindowsGuestToolNativeRouting.h").read_text(encoding="utf-8-sig")
assert re.search(r"\binline constexpr bool Enabled\s*=\s*false\s*;", routing)
for path in ("GuestTool/GuestTool.cpp", "NanaBox/MirroredNetworking.cpp",
             "GuestTool/WindowsGuestToolOwnedUpdate.h", "GuestTool/WindowsGuestToolSetup.cpp"):
    source = (ROOT / path).read_text(encoding="utf-8-sig")
    for forbidden in ("WindowsGuestToolNativeRendezvous", "WindowsGuestToolNativeGuardedUpdate",
                      "WindowsGuestToolNativePublisherTrustWindows", "WindowsGuestToolNativeLedgerWindows",
                      "--native-owned-update-worker", "Detached::Launch", "Detached::Run",
                      "TryUpgradeExistingGuarded"):
        assert forbidden not in source, (path, forbidden)
guest = (ROOT / "GuestTool/GuestTool.cpp").read_text(encoding="utf-8-sig")
gate = guest.index("if constexpr(NativeUpdate::Routing::Enabled)")
assert gate < guest.index("if(auto offline=NativeOfflineStatus", gate) < guest.index(
    "response=agent.Dispatch(request,parentSocket)", gate)
host = (ROOT / "NanaBox/MirroredNetworking.cpp").read_text(encoding="utf-8-sig")
status = host.index("bool NativeSignedGuestUpdateOffline(")
assert status < host.index("if constexpr(!Enabled)return true;", status) < host.index("GuestRequest(runtime", status)
print("Dormant native updater: production routing and worker-dispatch boundaries verified")
