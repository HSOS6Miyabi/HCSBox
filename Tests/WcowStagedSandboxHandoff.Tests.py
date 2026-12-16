"""Exercise the production staged sandbox and layer handoff without HCS or disk access."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--json-include", required=True, type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1] / "NanaBox"
sandbox = (root / "WcowSandbox.h").read_text(encoding="utf-8-sig")
transfer = sandbox.split("inline void ReturnToRegistration(", 1)[1].split("inline void AcquireReference(", 1)[0]
executor = (root / "WcowGuestStorageExecutor.h").read_text(encoding="utf-8-sig")
references = executor.split("enum class SandboxDisposition", 1)[1].split("class Executor", 1)[0]
fixture = r"""
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
using Json = nlohmann::json;
#define HRESULT_FROM_WIN32(x) (x)
enum { ERROR_BUSY = 1, ERROR_REVISION_MISMATCH };
namespace winrt {
struct hresult_error:std::runtime_error {
    explicit hresult_error(int):std::runtime_error("protected write rejected"){}
};
struct hresult_invalid_argument:std::runtime_error{
    hresult_invalid_argument():std::runtime_error("invalid request"){}
};
struct hresult_access_denied:std::runtime_error{
    hresult_access_denied():std::runtime_error("identity mismatch"){}
};
}
namespace HcsLayers {
std::uint64_t Unsigned(Json const& j) { return j.get<std::uint64_t>(); }
struct Catalog {
    Json State{{"Revision",1u},{"References",Json::array({"registration","mount","unrelated"})}};
    Json const& Snapshot() const { return State; }
    void Reference(std::string const& id,std::string const& consumer,bool acquire,std::uint64_t rev)
    {
        assert(id=="layer"&&consumer=="mount"&&!acquire&&State.at("Revision")==rev);
        auto& refs=State["References"];auto position=std::find(refs.begin(),refs.end(),Json(consumer));
        if(position!=refs.end()){refs.erase(position);State["Revision"]=rev+1;}
    }
};
struct Store {
    Catalog Layers;
    Json Sandbox{{"References",Json::array({"mount"})},{"Grant",nullptr}};
    bool LoseSandboxWriteReply=false;
    unsigned Transfers=0,LayerWrites=0;
    Catalog Read() const {return Layers;}
    void Publish(Catalog const& next) {Layers=next;++LayerWrites;}
};
}
namespace WcowSandbox {
using HcsLayers::Store;
struct Proof {std::string Id,Path,Identity,Witness;};
struct Pins {Pins(Store&,Proof const& p){assert(p.Id=="scratch");}};
void Id(std::string const& id) {assert(!id.empty());}
Json Read(Store& store,std::string const& id) {assert(id=="scratch");return store.Sandbox;}
Proof ReadProof(Store&,std::string const& id) {return {id,"path","identity","witness"};}
void Cas(Store& store,std::string const& id,Json const& expected,Json const& next)
{
    assert(id=="scratch"&&store.Sandbox==expected&&next.at("References")==Json::array({"registration"}));
    store.Sandbox=next;++store.Transfers;
    if(store.LoseSandboxWriteReply)throw winrt::hresult_error(ERROR_BUSY);
}
void Reference(Store& store,Proof const&,std::string const& receipt,bool acquire)
{
    assert(receipt=="mount"&&!acquire);store.Sandbox["References"]=Json::array();
}
inline void ReturnToRegistration(__TRANSFER__
}
namespace WcowGuestStorage {
struct Admission {
    struct Layer {std::string ManagedId;};
    std::vector<Layer> Layers{{"layer"}};
    std::string Receipt="mount",Child="registration",ScratchId="scratch",ScratchPath="path",
        ScratchIdentity="identity",ScratchWitness="witness";
};
enum class SandboxDisposition__REFERENCES__
}
int main()
{
    using HcsLayers::Store;
    using namespace WcowGuestStorage;
    auto denied=[](auto const& work){try{work();return false;}catch(std::runtime_error const&){return true;}};
    Admission a;
    Store interrupted;
    interrupted.LoseSandboxWriteReply=true;
    assert(denied([&]{References(interrupted,a,false,SandboxDisposition::KeepRegistration);}));
    assert(interrupted.Sandbox.at("References")==Json::array({"registration"}));
    assert(interrupted.LayerWrites==0 && interrupted.Transfers==1);
    interrupted.LoseSandboxWriteReply=false;
    References(interrupted,a,false,SandboxDisposition::KeepRegistration);
    assert(interrupted.Sandbox.at("References")==Json::array({"registration"})&&interrupted.Transfers==1);
    assert(interrupted.Layers.Snapshot().at("References")==Json::array({"registration","unrelated"}));

    for(Json row: {Json{{"Grant",nullptr},{"References",Json::array({"foreign"})}},
                   Json{{"Grant",Json::object()},{"References",Json::array({"mount"})}},
                   Json{{"Grant",nullptr},{"References",Json::array()}}})
    {
        Store conflicting;
        conflicting.Sandbox=row;
        assert(denied([&]{References(conflicting,a,false,SandboxDisposition::KeepRegistration);}));
        assert(conflicting.Sandbox==row&&conflicting.Transfers==0&&conflicting.LayerWrites==0);
    }
    Store ordinary;
    References(ordinary,a,false);
    assert(ordinary.Sandbox.at("References").empty()&&ordinary.Transfers==0&&ordinary.LayerWrites==1);
}
"""
compiler = shutil.which("cl") or shutil.which("g++") or shutil.which("clang++")
if not compiler:
    raise RuntimeError("A C++17 compiler is required")
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    cpp, exe = work / "test.cpp", work / "test.exe"
    cpp.write_text(fixture.replace("__TRANSFER__", transfer).replace("__REFERENCES__", references))
    include = args.json_include.resolve()
    if Path(compiler).stem.lower() == "cl":
        command = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", f"/I{include}", str(cpp), f"/Fe:{exe}"]
    else:
        command = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{include}", str(cpp), "-o", str(exe)]
    subprocess.run(command, cwd=work, check=True)
    subprocess.run([exe], cwd=work, check=True)
print("Staged sandbox handoff and lost publication fixtures passed")
