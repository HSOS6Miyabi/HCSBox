"""Source checks for delegated snapshot pin duration (no Windows or VM needed)."""
from pathlib import Path

file = Path(__file__).resolve().parents[1] / "NanaBox" / "RuntimeControl.cpp"
source = file.read_text(encoding="utf-8-sig")
worker = source.split("int NanaBox::RunRuntimeWorker", 1)[1]
assert worker.index("delegatedConfig.emplace") < worker.index("delegatedRoot.emplace")
assert worker.index("delegatedRoot.emplace") < worker.index("::SetCurrentDirectoryW")
callback = worker.split("verifyColdStart = [&]", 1)[1].split("auto Start =", 1)[0]
assert callback.index("ConsumeDelegatedColdStart") < callback.index("delegatedConfig.reset()")
assert callback.count(".reset()") == 1
assert "delegatedRoot.reset()" not in worker
assert "RuntimeStartReason::Normal, verifyColdStart" in worker
print("6 delegated snapshot pin lifetime checks passed")
