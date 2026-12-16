"""Compile the production filter evidence predicate with synthetic catalog rows."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--json-include", type=Path, required=True)
args = parser.parse_args()
source = (Path(__file__).resolve().parents[1] / "NanaBox/HcsLayerCatalog.h").read_text(encoding="utf-8-sig")
predicate = source.split("    static void ValidateFilterEvidence", 1)[1].split("public:", 1)[0]
validate = source.split("    static void Validate(Json const& value)", 1)[1].split("Json const& Snapshot", 1)[0]
completion = source.split("void CompleteFilter(", 1)[1]
assert "ValidateFilterEvidence(layer);" in validate
assert completion.index("ValidateFilterEvidence(layer)") < completion.index("Complete(id, nonce")
fixture = r"""
#include <nlohmann/json.hpp>
#include <cassert>
#include <stdexcept>
#include <string>
using Json = nlohmann::json;
namespace winrt { struct hresult_invalid_argument : std::runtime_error {
    explicit hresult_invalid_argument(const wchar_t*): std::runtime_error("invalid") {}
}; }
static void ValidateFilterEvidence__PRODUCTION__
bool pass(char const* op,char const* phase,char const* kind,unsigned owners) {
    Json refs = Json::array();
    for(unsigned i=0;i<owners;++i) refs.push_back(std::to_string(i));
    try { ValidateFilterEvidence(Json{{"Operation",op},{"Phase",phase},{"Kind",kind},{"References",refs}}); }
    catch(winrt::hresult_invalid_argument const&) { return false; }
    return true;
}
int main() {
    for (auto op : {"AttachStorageFilter","DetachStorageFilter"}) {
        for (auto phase : {"Pending","Uncertain"}) {
            assert(pass(op,phase,"Writable",1));
            assert(!pass(op,phase,"Writable",0));
            assert(!pass(op,phase,"Writable",2));
            assert(!pass(op,phase,"ReadOnly",1));
        }
        assert(!pass(op,"Deleted","Writable",0));
    }
    assert(pass("AttachStorageFilter","Ready","Writable",2));
    assert(!pass("AttachStorageFilter","Ready","Writable",0));
    assert(pass("DetachStorageFilter","Ready","Writable",0));
    // Ready + Detach means any subsequent references are runtime owners.
    assert(pass("DetachStorageFilter","Ready","Writable",1));
    assert(pass("DetachStorageFilter","Ready","Writable",2));
    assert(pass("ImportOCI","Ready","ReadOnly",0));
}
"""
compiler = shutil.which("cl") or shutil.which("g++") or shutil.which("clang++")
if not compiler:
    raise RuntimeError("A C++17 compiler is required")
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    cpp, exe = work / "test.cpp", work / "test.exe"
    cpp.write_text(fixture.replace("__PRODUCTION__", predicate))
    include = args.json_include.resolve()
    if Path(compiler).stem.lower() == "cl":
        command = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", f"/I{include}", str(cpp), f"/Fe:{exe}"]
    else:
        command = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{include}", str(cpp), "-o", str(exe)]
    subprocess.run(command, cwd=work, check=True)
    subprocess.run([exe], cwd=work, check=True)
print("24 filter evidence cases and 2 production wiring checks passed")
