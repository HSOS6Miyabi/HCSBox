"""The disabled launcher explains the build-level block before contacting RPC."""
from pathlib import Path

base = Path(__file__).resolve().parents[1]
source = (base / "NanaBox/NanaBox.cpp").read_text(encoding="utf-8-sig")
branch = source.split('L"--authorized-start"', 1)[1].split('L"--authorized-shutdown"', 1)[0]
gate = branch.index("RequireDelegatedColdStartHostInputsVerified()")
assert branch.index("Count != 3") < gate < branch.index("return ERROR_NOT_SUPPORTED")
offline = branch[gate:]
assert "ERROR_NOT_SUPPORTED" in offline and "return static_cast<int>(error.code())" in offline
assert "No request was sent" in offline and "未发送请求" in offline
assert "Changing your grant will not enable it" in offline and "更改授权不会启用" in offline
assert "::MessageBoxW" in offline and "MB_ICONINFORMATION" in offline
assert "GuestFilesystemInventoryRpc::" not in offline
print("6 cold-start blocked UI source checks passed")
