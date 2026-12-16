"""Host native-installer review: all packets and runtime observations are fixtures."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
program = r'''
#include "NanaBox/GuestNativeSetupReview.h"
#include "GuestTool/WindowsGuestToolRegistrationModel.h"
#include <nlohmann/json.hpp>
#include <cassert>
#include <stdexcept>
using namespace NanaBox::GuestNativeSetupReview;
using J=nlohmann::json;
int main()
{
    J info={{"OperatingSystem","Windows"},{"Architecture","AMD64"},
        {"GuestPackage",{{"Platform","windows-x64"},{"NativeSetupStatusVersion",1}}}};
    using NanaBox::GuestToolSetup::RegistrationReadback;
    using NanaBox::GuestToolSetup::PairCompatibility;
    using R=NanaBox::GuestToolSetup::Registration;
    J reply=RegistrationReadback<J>(PairCompatibility(R::DefaultShape,R::DefaultShape));
    int calls=0, checkpoints=0;
    auto identity=[&]{return info;};
    auto status=[&](bool withServiceAcl){assert(!withServiceAcl);++calls;return reply;};
    auto current=[&]{++checkpoints;return true;};
    auto noCall=[&](Outcome outcome)
    {
        auto const before=calls;
        assert(Inspect(identity,status,current)==outcome && calls==before);
    };
    assert(Inspect(identity,status,current)==Outcome::DefaultRegistrationShape);
    assert(calls==1 && checkpoints==2);
    info["Architecture"]="ARM64";
    noCall(Outcome::UnsupportedPlatform);
    info["Architecture"]="AMD64";
    info["GuestPackage"]["Platform"]="windows-arm64";
    noCall(Outcome::GuestNotVerified);
    info["GuestPackage"]["Platform"]="windows-x64";
    info["GuestPackage"].erase("NativeSetupStatusVersion");
    noCall(Outcome::NotAdvertised);
    info["GuestPackage"]["NativeSetupStatusVersion"]=true;
    noCall(Outcome::NotAdvertised);
    info["GuestPackage"]["NativeSetupStatusVersion"]=2;
    noCall(Outcome::NotAdvertised);
    info["GuestPackage"]["NativeSetupStatusVersion"]=1;
    assert(Inspect(identity,status,[]{return false;})==Outcome::RuntimeChanged && calls==1);
    checkpoints=0;
    assert(Inspect(identity,status,[&]{return ++checkpoints==1;})==Outcome::RuntimeChanged && calls==2);
    auto timeout=[]()->J{throw std::runtime_error("no reply");};
    assert(Inspect(timeout,status,current)==Outcome::GuestNotVerified && calls==2);
    assert(Inspect(identity,[&](bool){return timeout();},current)==Outcome::StatusNotVerified);
    assert(Read(reply)==Outcome::DefaultRegistrationShape);
    auto extended=RegistrationReadback<J>("DefaultRegistrationShape",true,
        NanaBox::GuestToolSetup::ServiceAcl::RestrictedConfigWriters);
    info["GuestPackage"]["NativeSetupStatusMaxVersion"]=2;
    assert(Inspect(identity,[&](bool withServiceAcl){assert(withServiceAcl);return extended;},current)
        ==Outcome::DefaultServiceAclRestricted);
    assert(Read(extended)==Outcome::StatusNotVerified);
    assert(Read(reply,true)==Outcome::StatusNotVerified);
    extended["ServiceAclEvidence"]="Unverified";
    assert(Read(extended,true)==Outcome::DefaultServiceAclUnverified);
    extended["ServiceAclEvidence"]="NonDefault";
    assert(Read(extended,true)==Outcome::DefaultServiceAclNonDefault);
    extended["ServiceAclEvidence"]="trust-me";
    assert(Read(extended,true)==Outcome::StatusNotVerified);
    extended["ServiceAclEvidence"]="RestrictedConfigWriters";
    extended["OwnershipVerified"]=true;
    assert(Read(extended,true)==Outcome::StatusNotVerified);
    assert(Read(RegistrationReadback<J>(PairCompatibility(R::DefaultShape,R::Disabled)))==Outcome::Disabled);
    assert(Read(RegistrationReadback<J>(PairCompatibility(R::NonDefault,R::DefaultShape)))==Outcome::Customized);
    assert(Read(RegistrationReadback<J>(PairCompatibility(R::Missing,R::DefaultShape)))==Outcome::Partial);
    assert(Read(RegistrationReadback<J>(PairCompatibility(R::Settling,R::DefaultShape)))==Outcome::Unsettled);
    reply["OwnershipVerified"]=true;
    assert(Read(reply)==Outcome::StatusNotVerified);
    reply["OwnershipVerified"]=false;
    reply["PayloadVerified"]=0;
    assert(Read(reply)==Outcome::StatusNotVerified);
    reply["PayloadVerified"]=false;
    reply["NativeUpdateEnabled"]=true;
    assert(Read(reply)==Outcome::StatusNotVerified);
    reply["NativeUpdateEnabled"]=false;
    reply["Registration"]="surprise";
    assert(Read(reply)==Outcome::StatusNotVerified);
    reply["Registration"]="Partial";
    assert(Read(reply)==Outcome::Partial);
    reply["Version"]=true;
    assert(Read(reply)==Outcome::StatusNotVerified);
}
'''
with tempfile.TemporaryDirectory(prefix="guest-native-setup-review-") as directory:
    source = Path(directory) / "probe.cpp"
    binary = Path(directory) / "probe"
    source.write_text(program)
    include = os.environ.get("HCSBOX_TEST_JSON_INCLUDE", str(root / "ThirdParty"))
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), "-I", include, str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

load = lambda name: (root / "NanaBox" / name).read_text(encoding="utf-8-sig")
transport = load("MirroredNetworking.cpp").split("NanaBox::ReadNativeGuestSetupStatus(",1)[1].split(
    "NanaBox::ReadGuestPackageReceipt(",1)[0]
host = load("GuestPackageManage.h").split('if (action=="InspectNativeSetup")',1)[1].split(
    'bool const inspectMedia',1)[0]
view = load("GuestPackageView.h")
assert "RegisterGuestSocket(" not in transport and transport.count("GuestRequest(")==2
assert '"NativeSetupStatus"' in transport and "Json::object()" in transport and "1024" in transport
assert "NativeSigned" not in transport and '"Commit"' not in transport
assert host.index('platform!="windows-x64"') < host.index("ReadNativeGuestSetupStatus")
assert "original==Resolve()" in host and "if (!current()) result=Outcome::RuntimeChanged" in host
assert "FetchGuestPackage(" not in host and "ManageGuestPackage(" not in host and "GuestToolMedia" not in host
assert 'InspectNativeSetup.IsEnabled(!Busy && Platform.SelectedIndex()==GuestPlatformIndex("windows-x64"))' in view
print("Host native installer readback: platform, exact runtime, bounded response and no dispatch verified")

protocol = (root / "GuestTool/GuestPackageProtocol.h").read_text()
assert 'if (parentSocket && platform=="windows-x64" && Privileged())' in protocol
assert 'info["NativeSetupStatusVersion"]=1' in protocol and 'info["NativeSetupStatusMaxVersion"]=2' in protocol
assert 'withServiceAcl?Json{{"Version",2}}:Json::object()' in transport
assert 'action == "NativeSetupStatus"' in protocol and "RegistrationReadback<Json>" in protocol
