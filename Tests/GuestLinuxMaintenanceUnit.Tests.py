"""Ensure Linux package install and native maintenance agree on the exact unit."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
native = (root / "GuestTool/GuestPackageLinux.h").read_text()
installer = (root / "GuestTool/InstallLinuxGuestPackage.sh").read_text()
expected = re.search(r'GuestMaintenanceTemplate = R"UNIT\((.*?)\)UNIT";', native, re.S)[1]
emitted = re.search(r"^# Managed by NanaBox Guest Services v1\n\[Unit\]\nDescription=NanaBox guest package maintenance.*?(?=^UNIT$)", installer, re.S | re.M)[0]
assert expected == emitted
assert "O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC" in native
assert "GuestMaintenanceTemplateMatches(GuestMaintenanceUnit)" in native
assert 'execl("/usr/bin/systemctl", "systemctl", "--no-block", "start", unit.c_str(),' in native
assert "systemd-run" not in native
print("Linux maintenance checks exact packaged systemd template without systemd-run")
