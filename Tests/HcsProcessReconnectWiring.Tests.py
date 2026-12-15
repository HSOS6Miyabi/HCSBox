"""Source checks for owner's cursor resume, stale epochs and no auto replay."""
from pathlib import Path
code = Path(__file__).resolve().parents[1] / "NanaBox"
def read(name):
    return (code / name).read_text(encoding="utf-8-sig")
manager = read("HcsOwnedProcessManager.h")
streams = read("HcsProcessStreams.h")
view = read("HcsProcessManagerView.h")
adopt = manager.split("void RequireCurrentAttachedSession", 1)[1].split("nlohmann::json AttachExisting", 1)[0]
attach = manager.split("nlohmann::json AttachExisting", 1)[1].split("nlohmann::json InspectExisting", 1)[0]
inspect = manager.split("nlohmann::json InspectExisting", 1)[1].split("OwnedProcessManager(", 1)[0]
report = streams.split("nlohmann::json InspectInputCursor", 1)[1].split("nlohmann::json Read(", 1)[0]
assert manager.count('"InputCursor"') == 2
assert "std::lock_guard lock(pipe.Gate)" in report and "AcceptedOffset" in report and "pipe.Closing" in report
assert 'if(expected!=pipe.Accepted)' in streams and streams.index('if(expected!=pipe.Accepted)') < streams.index("pipe.Accepted+=bytes.size()")
assert 'result.value("RuntimeId", std::string()) != Runtime' in view
assert 'if (!expected) throw' in view and 'request["ExpectedInputOffset"] = *expected' in view
assert 'InputCursors[request.at("SessionId").get<std::string>()].Invalidate()' in view
assert not any(needle in report for needle in ["Functions.Open", "Write(", "CloseInput("])
assert adopt.count("RequireCurrentProcess") == 2 and 'status.contains("CreateTimestamp")' in adopt and "CheckEpoch()" in adopt
assert attach.index("RequireCurrentProcess") < attach.index("Functions.Open") < attach.rindex("RequireCurrentAttachedSession")
assert "GENERIC_READ" in inspect and "QueryProcessHandle(process,request.ProcessId)" in inspect and inspect.count("CheckEpoch()") == 2
assert 'MutationAuthorized",false' in inspect and "Functions.Create" not in attach + inspect
print("11 process reconnect wiring checks passed")
