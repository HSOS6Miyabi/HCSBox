"""Portable native setup intent confirmation and write-boundary check."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="guest-setup-intent-") as td:
    target = Path(td) / "setup"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(root / "Tests/WindowsGuestToolSetupResultTests.cpp"), "-o", str(target)], check=True)
    subprocess.run([str(target)], check=True)
setup = (root / "GuestTool/WindowsGuestToolSetup.cpp").read_text(encoding="utf-8-sig")
engine = (root / "GuestTool/WindowsGuestToolOwnedUpdate.h").read_text(encoding="utf-8-sig")
main = setup.split("int WINAPI wWinMain", 1)[1]
order = ["intent=SetupIntent::Automatic", "if (interactive)", "InspectDefaultRegistrationPair(false,evidence)",
         "ReviewRegistration(current)", "if (intent==SetupIntent::Refuse)",
         "MessageBoxW(nullptr,prompt", "return ERROR_CANCELLED", "Install(module,intent)"]
positions = [main.index(token) for token in order]
assert positions == sorted(positions)
install = setup.split("bool Install(HINSTANCE module", 1)[1].split("int WINAPI wWinMain", 1)[0]
assert install.index("},intent))return true;") < install.index("CreateInstallDirectory(directory)")
preflight = engine.split("bool TryUpgradeExisting(", 1)[1]
assert "SetupIntent::Automatic" in preflight
order = ["toolExists!=networkExists", "ApprovedPair(intent,toolExists)",
         "RequireMissingLegacyTask();", "if(!toolExists)return false;", "Upgrade(stageVerified"]
positions = [preflight.index(token) for token in order]
assert positions == sorted(positions)
print("Native setup review and engine intent fence fixtures passed")
