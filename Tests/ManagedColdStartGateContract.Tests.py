"""Compile and execute the exact OFF guard with a stub HRESULT ABI, not HCSBox."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "NanaBox"
service = (root / "RuntimeService.cpp").read_text(encoding="utf-8-sig")
worker = (root / "RuntimeControl.cpp").read_text(encoding="utf-8-sig")
ui = (root / "NanaBox.cpp").read_text(encoding="utf-8-sig")
gate = re.search(r"void NanaBox::RequireDelegatedColdStartHostInputsVerified\(\)\s*\{[^}]+\}", service)
assert gate
token = "RequireDelegatedColdStartHostInputsVerified()"
request = service.split("nlohmann::json NanaBox::RequestDelegatedColdStart", 1)[1]
assert request.index(token) < request.index("RuntimeInteractiveUserSid") < request.index("store.Edit")
consume = service.split("void NanaBox::ConsumeDelegatedColdStart", 1)[1]
assert consume.index(token) < consume.index("StoragePin")
supervisor = service.split('if (Action == "DelegatedStart")', 1)[1]
assert supervisor.index(token) < supervisor.index("auto vm = Launch")
assert worker.split("int NanaBox::RunRuntimeWorker", 1)[1].index(token) < worker.split(
    "int NanaBox::RunRuntimeWorker", 1)[1].index("delegatedConfig.emplace")
# Bound the check to the next full CLI dispatch condition, not a particular
# later option name. The shutdown-status branch has its own operation.
dispatch = list(re.finditer(
    r'(?m)^\s*if \(Count > 1 && 0 == ::_wcsicmp\(Arguments\[1\], L"(--[^"]+)"\)\)',
    ui,
))
matches = [i for i, match in enumerate(dispatch) if match.group(1) == "--authorized-start"]
assert len(matches) == 1 and matches[0] + 1 < len(dispatch)
index = matches[0]
branch = ui[dispatch[index].end():dispatch[index + 1].start()]
assert branch.strip().endswith("}")
assert re.search(r'return ERROR_NOT_SUPPORTED;[^\n]*\n\s*}\s*$', branch)
assert branch.index(token) < branch.index("return ERROR_NOT_SUPPORTED")
assert "GuestFilesystemInventoryRpc::" not in branch

with tempfile.TemporaryDirectory(prefix="hcs-exact-off-gate-") as temp:
    source = Path(temp) / "gate.cpp"
    binary = Path(temp) / "gate"
    source.write_text("""
namespace NanaBox { void RequireDelegatedColdStartHostInputsVerified(); }
namespace winrt {
struct hresult_error {
    unsigned value;
    hresult_error(unsigned code, wchar_t const*) : value(code) {}
};
}
constexpr unsigned ERROR_NOT_SUPPORTED=50;
constexpr unsigned HRESULT_FROM_WIN32(unsigned n) { return 0x80070000u | n; }
""" + gate.group() + """
int main()
{
    try { NanaBox::RequireDelegatedColdStartHostInputsVerified(); }
    catch (winrt::hresult_error const& e) { return e.value==0x80070032u ? 0 : 1; }
    return 2;
}
""", encoding="utf-8")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(binary)], check=True, timeout=120)
    subprocess.run([str(binary)], check=True, timeout=5)
print("Exact OFF guard returns ERROR_NOT_SUPPORTED in stub plus five gate-order checks")
