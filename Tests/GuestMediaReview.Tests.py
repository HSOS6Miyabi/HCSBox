"""Exercise exact-owner ambiguous DVD readback without starting a guest."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
fixture = r'''
#include "NanaBox/GuestMediaReview.h"
#include <cassert>
using namespace NanaBox::GuestMediaReview;
int main()
{
    assert(RouteFromMedia("windows-arm64",true)==InstallerRoute::WindowsArm64Native);
    assert(RouteFromMedia("windows-arm64",false)==InstallerRoute::Unknown);
    assert(RouteFromMedia("windows-x64",true)==InstallerRoute::WindowsX64Native);
    assert(RouteFromMedia("windows-x64",false)==InstallerRoute::WindowsX64Script);
    assert(RouteFromMedia("linux-amd64",false)==InstallerRoute::Linux);
    assert(RouteFromMedia("linux-arm64",false)==InstallerRoute::Linux);
    assert(!MayOfferContinuation(InstallerRoute::Unknown, Operation::None,true,true,true));
    for (auto pending : {0, 1, 2})
        for (auto exactRuntime : {false, true})
            for (auto ownerRecord : {false, true})
                for (auto exactStage : {false, true})
                {
                    assert(CanResolve(static_cast<Operation>(pending), exactRuntime, ownerRecord, exactStage)
                        == (pending == 1 && exactRuntime && ownerRecord && exactStage));
                    assert(MayOfferContinuation(InstallerRoute::WindowsX64Native,static_cast<Operation>(pending),
                        exactRuntime,ownerRecord,exactStage)==(pending==0 && exactRuntime && ownerRecord && exactStage));
                }
}
'''
with tempfile.TemporaryDirectory(prefix="guest-media-review-") as directory:
    source = Path(directory) / "review.cpp"
    binary = Path(directory) / "review"
    source.write_text("#include <initializer_list>\n" + fixture)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

read = lambda file: (root / "NanaBox" / file).read_text(encoding="utf-8-sig")
host, view, worker, protocol = map(read, ("GuestPackageManage.h", "GuestPackageView.h",
                                        "VirtualMachineRuntime.cpp", "RuntimeControlProtocol.h"))
inspect = host.split("        if (inspectMedia)\n", 1)[1].split('        if (action=="Eject")', 1)[0]
assert inspect.index("MediaInstance != current") < inspect.index("media(request)")
assert inspect.index("current==Resolve()") < inspect.index("CanResolve")
assert 'if (canIdentify) request["Stage"]=MediaStage' in inspect and "ManageGuestPackage" not in inspect
assert inspect.index("PendingMedia != GuestMediaReview::Operation::None) return mediaUnknown()") < inspect.index("MayOfferContinuation")
assert inspect.index("MayOfferContinuation") < inspect.index("return status")
assert "MediaInstance==current" in inspect
assert "continueMedia()" in inspect and "RouteFromMedia(platform,launcher)" in host
assert "MountGuestToolMedia(" not in inspect and "EjectGuestToolMedia(" not in inspect
assert 'action != "Query" && !inspectMedia' in host
assert 'GuestSetupMediaOnly(platform) && !ssh && !inspectMedia' in host
assert host.count("media(mount)") == 1
mount = host.split('        if(action=="Install")', 1)[1]
assert mount.index("PendingMedia=GuestMediaReview::Operation::Mount") < mount.index("iso.clear()") < mount.index("media(mount)")
assert mount.index("media(mount)") < mount.index("current!=Resolve()") < mount.index("return continueMedia()")
native = worker.split('    if (request.at("Action") == "Inspect")', 1)[1].split('    if (request.at("Action") == "Eject"', 1)[0]
assert 'm_GuestToolStage->Iso == requested' in native and 'm_GuestToolStage->Mounted' in native
assert '{"NativeAttachmentVerified", false}' in native
for forbidden in ("MountGuestToolMedia(", "EjectGuestToolMedia(", "CreateFile", "DynamicMemoryTransition", "Modify("):
    assert forbidden not in native, forbidden
assert 'InspectMedia.IsEnabled(!Busy)' in view and '"Check installer DVD"' in view
assert 'request.at("Action")=="Inspect"' in protocol
print("Guest tools DVD owner/cache evidence and no-repeat UI checks passed")
