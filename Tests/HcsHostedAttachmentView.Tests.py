"""Source-contract checks for the hosted-only readback UI (no HCS)."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] /
          "NanaBox/HcsHostedContainerView.h").read_text(encoding="utf-8-sig")
inspect = source.split("auto inspect=[weak]", 1)[1].split("auto apply=[weak]", 1)[0]
guide = source.split("inline wchar_t const* HostedAttachmentGuidance", 1)[1].split("struct HostedView", 1)[0]
assert inspect.count("HcsContainers::Execute(request)") == 1
assert '"HcsContainerStatus"' in inspect and '"ExpectedEpoch",item.at("Epoch")' in inspect
assert 'result.at("Container").at("Id")==request.at("Id")' in inspect
assert 'result.at("Container").at("Epoch")==request.at("ExpectedEpoch")' in inspect
assert inspect.index("co_await ui") < inspect.index('current.at("Epoch")==request.at("ExpectedEpoch")')
assert inspect.index('current.at("Epoch")==request.at("ExpectedEpoch")') < inspect.index("s->AttachmentStatus.Text(text)")
for command in ("HcsContainerRecover", "HcsContainerDelete", "HcsContainerCreate", "HcsContainerStop"):
    assert command not in inspect, command
for evidence in ("CreationOutcomeUnverified", "CleanupIncomplete", "ChildAbsentReleaseUnproven",
                 "IntentUnsettled", "ObservationConflict", "BindingUnverified", "ReleaseRecorded",
                 "ChildPresent", "NoCurrentAttachmentRecorded"):
    assert evidence in guide, evidence
assert "attachment.dump" not in guide and "No release was verified" in guide
print("Hosted attachment inspection retains exact selection and read-only request boundaries")
