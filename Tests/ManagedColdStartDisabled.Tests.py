"""Defense in depth: even a pre-existing ticket cannot start a delegated worker."""
from pathlib import Path
root = Path(__file__).resolve().parents[1] / "NanaBox"
service = (root / "RuntimeService.cpp").read_text(encoding="utf-8-sig")
worker = (root / "RuntimeControl.cpp").read_text(encoding="utf-8-sig")
gate = service.split("void NanaBox::RequireDelegatedColdStartHostInputsVerified()", 1)[1].split(
    "nlohmann::json NanaBox::RequestDelegatedColdStart", 1)[0]
assert "throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)" in gate
assert "if (" not in gate
for start, later in [
    ("nlohmann::json NanaBox::RequestDelegatedColdStart", "RuntimeInteractiveUserSid"),
    ("void NanaBox::ConsumeDelegatedColdStart", "CanonicalNativeCheckpointId"),
    ('if (Action == "DelegatedStart")', "auto vm = Launch"),
]:
    body = service.split(start, 1)[1]
    assert body.index("RequireDelegatedColdStartHostInputsVerified()") < body.index(later)
worker = worker.split("int NanaBox::RunRuntimeWorker", 1)[1]
assert worker.index("if (!DelegatedTicket.empty())") < worker.index("RequireDelegatedColdStartHostInputsVerified()")
assert worker.index("RequireDelegatedColdStartHostInputsVerified()") < worker.index("delegatedConfig.emplace")
print("7 delegated cold-start fail-closed checks passed")
