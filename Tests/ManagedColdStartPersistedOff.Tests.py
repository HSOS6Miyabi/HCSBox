"""Source checks only: no service, catalog, VM or Windows calls occur."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "NanaBox"
read = lambda name: (root / name).read_text(encoding="utf-8-sig")
service = read("RuntimeService.cpp")
rpc = read("GuestFilesystemInventoryRpcServer.cpp")
runtime = read("VirtualMachineRuntime.cpp")
marker = service.split("bool PersistedDelegatedColdStart", 1)[1].split("void RequireNoPersistedDelegatedColdStart", 1)[0]
assert 'row.contains("DelegatedLaunch") || row.contains("DelegatedStart")' in marker
assert 'action != row.end() && *action == "DelegatedStart"' in marker
adopt = service.split("bool Adopt(", 1)[1]
assert adopt.index("PersistedDelegatedColdStart(Profile)") < adopt.index("QueryRuntimeControlProcessId")
quarantine = service.split("auto QuarantineColdLaunch", 1)[1]
assert quarantine.index("PersistedDelegatedColdStart(profile)") < quarantine.index("State.Store.Patch")
initial = service.split('for (auto const& Vm : Initial["Machines"])', 1)[1]
assert initial.index("PersistedDelegatedColdStart(Vm)") < initial.index("Adopt(") < initial.index("StartIfRunning")
reconnect = service.split("auto RecoverOwners", 1)[1]
assert reconnect.index("PersistedDelegatedColdStart(Profile)") < reconnect.index("Adopt(")
loop = service.split('for (auto const& Profile : Data["Machines"])', 1)[1]
assert loop.index("PersistedDelegatedColdStart(Profile)") < loop.index("Workers.find") < loop.index("storePin.emplace")
assert loop.index("PersistedDelegatedColdStart(Profile)") < loop.index('if (Action == "Start")')
discover = service.split('diagnostic("DelegatedColdStartDisabled"', 1)[1]
assert discover.index("continue;") < discover.index('profile.value("ProcessId"')
assert "NbgfiServer_ManagedColdStart" not in rpc
start = runtime.split("void NanaBox::VirtualMachineRuntime::Start", 1)[1]
assert start.index("if (VerifyColdStart)") < start.index("RequireDelegatedColdStartHostInputsVerified()") < start.index("ReadAllTextFromUtf8TextFile")
from hashlib import sha256
for name, expected in [('GuestFilesystemInventory.acf', '2b494c164bda870b0be0e1cac9cf37334650bf3d86e1d7ce376b6c8b47a5404e'), ('GuestFilesystemInventory.idl', 'd179c9996229e17acf3c548376c57609a7f9ca6f0c543caaccd5e0bd0c9467e6'), ('GuestFilesystemInventoryRpc.h', '1e14f8b02c140015907e2874744c1f39e4218fc840d5d7760f381dd4ff6a4b6d'), ('GuestFilesystemInventoryRpcClient.cpp', 'c15ac912d994e376194772d8932f1fd45fe5476f63c2c970f3d39f8b8e865f08'), ('GuestFilesystemInventoryRpcServer.cpp', '2326772123eb94105eb557f2c0c8cda43d38499647c6e83b0035f9e4a284ad0c')]:
    data=(root / name).read_bytes()
    assert sha256(data.replace(b"\r\n", b"\n")).hexdigest() == expected, name
print("16 dormant persisted-state and ordinary fallthrough source checks passed")

# Exercise the exact source classifier against an argument-only stand-in.
with tempfile.TemporaryDirectory(prefix="hcs-cold-marker-model-") as temp:
    source = Path(temp) / "marker.cpp"
    executable = Path(temp) / "marker"
    source.write_text("""
#include <cassert>
#include <map>
#include <string>
struct Json {
    std::map<std::string,std::string> values;
    bool contains(char const* key) const { return values.count(key) != 0; }
    struct Iterator {
        std::map<std::string,std::string>::const_iterator i;
        bool operator!=(Iterator other) const { return i!=other.i; }
        std::string const& operator*() const { return i->second; }
    };
    Iterator find(char const* key) const { return {values.find(key)}; }
    Iterator end() const { return {values.end()}; }
};
bool PersistedDelegatedColdStart""" + marker + """
int main()
{
    assert(!PersistedDelegatedColdStart(Json{}));
    assert(!PersistedDelegatedColdStart(Json{{{"PendingAction","Start"}}}));
    assert(!PersistedDelegatedColdStart(Json{{{"PendingAction","Stop"}}}));
    assert(PersistedDelegatedColdStart(Json{{{"PendingAction","DelegatedStart"}}}));
    assert(PersistedDelegatedColdStart(Json{{{"DelegatedLaunch","malformed"}}}));
    assert(PersistedDelegatedColdStart(Json{{{"DelegatedStart","malformed"},{"PendingAction","Stop"}}}));
}
""", encoding="utf-8")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(source),
                    "-o", str(executable)], check=True, timeout=120)
    subprocess.run([str(executable)], check=True, timeout=5)
print("Six exact classifier model checks passed")
