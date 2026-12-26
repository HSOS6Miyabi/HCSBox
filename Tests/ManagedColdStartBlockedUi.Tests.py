"""The disabled launcher explains the build-level block before contacting RPC."""
from pathlib import Path
import re

base = Path(__file__).resolve().parents[1]
source = (base / "NanaBox/NanaBox.cpp").read_text(encoding="utf-8-sig")
# Bound the check to the next full CLI dispatch condition, not a particular
# later option name. The shutdown-status branch has its own operation.
dispatch = list(re.finditer(
    r'(?m)^\s*if \(Count > 1 && 0 == ::_wcsicmp\(Arguments\[1\], L"(--[^"]+)"\)\)',
    source,
))
matches = [i for i, match in enumerate(dispatch) if match.group(1) == "--authorized-start"]
assert len(matches) == 1 and matches[0] + 1 < len(dispatch)
index = matches[0]
branch = source[dispatch[index].end():dispatch[index + 1].start()]
assert branch.strip().endswith("}")
assert re.search(r'return ERROR_NOT_SUPPORTED;[^\n]*\n\s*}\s*$', branch)
gate = branch.index("RequireDelegatedColdStartHostInputsVerified()")
assert branch.index("Count != 3") < gate < branch.index("return ERROR_NOT_SUPPORTED")
offline = branch[gate:]
assert "ERROR_NOT_SUPPORTED" in offline and "return static_cast<int>(error.code())" in offline
assert "No request was sent" in offline and "未发送请求" in offline
assert "Changing your grant will not enable it" in offline and "更改授权不会启用" in offline
assert "::MessageBoxW" in offline and "MB_ICONINFORMATION" in offline
# The entire branch, not just the post-gate slice, must remain offline.
assert "GuestFilesystemInventoryRpc::" not in branch
assert "GuestFilesystemInventoryRpc::" not in offline
print("Cold-start blocked UI source checks passed (whole branch and post-gate offline)")
