"""Portable exact registration preflight tests; no SCM access."""
import os
import re
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
program = r'''
#include "GuestTool/WindowsGuestToolRegistrationModel.h"
#include <cassert>
using namespace NanaBox::GuestToolSetup;
using R = Registration;
int main()
{
    constexpr std::wstring_view core = LR"("C:\Program Files\NanaBox GuestTool\nanabox-guest-tool.exe" --service)";
    constexpr std::wstring_view net = LR"("C:\Program Files\NanaBox GuestTool\nanabox-guest-tool.exe" --service --network)";
    assert(ExactDefaultRegistration(core,L"LOCALsystem",true,false,core));
    assert(ExactDefaultRegistration(net,L"LocalSystem",true,false,net));
    assert(!ExactDefaultRegistration(core,L"LocalSystem",true,false,net));
    assert(!ExactDefaultRegistration(core,L"NT AUTHORITY\\LocalService",true,false,core));
    assert(!ExactDefaultRegistration(core,L"LocalSystem",true,true,core));
    assert(!ExactDefaultRegistration(core,L"LocalSystem",false,false,core));
    assert(!ExactDefaultRegistration(LR"("C:\Program Files\NanaBox GuestTool\nanabox-guest-tool.exe" --service --allow-clock-set)",L"LocalSystem",true,false,core));
    assert(!ExactDefaultRegistration(core,L"",true,false,core));
    assert(InspectRegistration(true,false,true)==R::DefaultShape);
    assert(InspectRegistration(true,false,false)==R::Settling);
    assert(InspectRegistration(true,true,true)==R::Disabled);
    assert(InspectRegistration(false,true,false)==R::NonDefault);
    assert(std::string_view(PairCompatibility(R::Missing,R::Missing))=="NotInstalled");
    assert(std::string_view(PairCompatibility(R::DefaultShape,R::Missing))=="Partial");
    assert(std::string_view(PairCompatibility(R::Unavailable,R::Missing))=="Unavailable");
    assert(std::string_view(PairCompatibility(R::NonDefault,R::DefaultShape))=="Customized");
    assert(std::string_view(PairCompatibility(R::DefaultShape,R::Disabled))=="Disabled");
    assert(std::string_view(PairCompatibility(R::Settling,R::DefaultShape))=="Unsettled");
    assert(std::string_view(PairCompatibility(R::DefaultShape,R::DefaultShape))=="DefaultRegistrationShape");
    using A=ServiceAcl;
    using K=AceKind;
    assert(BeginServiceAcl(true,true)==A::RestrictedConfigWriters);
    assert(BeginServiceAcl(false,true)==A::NonDefault);
    assert(BeginServiceAcl(true,false)==A::NonDefault);
    assert(ObserveServiceAce(A::RestrictedConfigWriters,K::Allow,true,true)==A::RestrictedConfigWriters);
    assert(ObserveServiceAce(A::RestrictedConfigWriters,K::Allow,false,false)==A::RestrictedConfigWriters);
    assert(ObserveServiceAce(A::RestrictedConfigWriters,K::Allow,false,true)==A::NonDefault);
    assert(ObserveServiceAce(A::RestrictedConfigWriters,K::Deny,false,true)==A::RestrictedConfigWriters);
    assert(ObserveServiceAce(A::RestrictedConfigWriters,K::Other,true,false)==A::Unverified);
    assert(ObserveServiceAce(A::Unverified,K::Allow,false,true)==A::NonDefault);
    assert(PairServiceAcl(A::RestrictedConfigWriters,A::Unverified)==A::Unverified);
    assert(PairServiceAcl(A::NonDefault,A::Unverified)==A::NonDefault);
    assert(PairServiceAcl(A::RestrictedConfigWriters,A::RestrictedConfigWriters)==A::RestrictedConfigWriters);
}
'''
with tempfile.TemporaryDirectory(prefix="guest-registration-probe-") as td:
    source = Path(td) / "probe.cpp"
    binary = Path(td) / "probe"
    source.write_text(program)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

read = lambda path: (root / "GuestTool" / path).read_text(encoding="utf-8-sig")
wire = read("GuestPackageProtocol.h").split("Json Dispatch", 1)[1]
probe = read("WindowsGuestToolRegistrationProbe.h")
engine = read("WindowsGuestToolOwnedUpdate.h")
assert wire.index("!Privileged()") < wire.index('action == "NativeSetupStatus"') < wire.index("Reap();")
assert wire.index('action == "NativeSetupStatus"') < wire.index("GuestPackageMaintenanceUnavailable()")
scope = wire.split('action == "NativeSetupStatus"', 1)[1].split("#endif", 1)[0]
assert "Fields(settings,{})" in scope and "InspectDefaultRegistrationPair(withServiceAcl,acl)" in scope
assert "IsValidSecurityDescriptor" in probe and "needed>8192" in probe
assert "if (exact && canReadAcl) acl=InspectServiceConfigAcl(service.value)" in probe
assert "RegistrationReadback<Json>" in scope
model = read("WindowsGuestToolRegistrationModel.h")
assert '{"NativeUpdateEnabled",false}' in model and '{"OwnershipVerified",false}' in model
assert "SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS" in probe
for forbidden in ("LockNativeSetup", "RequireMissingLegacyTask", "CreateProcessW", "CreateFileW",
                  "StartServiceW", "ControlService", "SERVICE_STOP", "SERVICE_START"):
    assert not re.search(r'\b' + forbidden + r'\b', probe), forbidden
assert "ExactDefaultRegistration" in probe and "ExactDefaultRegistration" in engine
assert "GetSecurityInfo(service.value" in engine and "RequireMissingLegacyTask();" in engine
print("Native Guest Tool setup SCM shape fixtures passed (no SCM call executed)")
