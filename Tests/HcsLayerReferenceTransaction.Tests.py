"""Compile the production reference transaction against a synthetic catalog."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--json-include", required=True, type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
source = (root / "NanaBox/HcsLayerCatalog.h").read_text(encoding="utf-8-sig")
advance = source.split("    void Advance(", 1)[1].split("public:", 1)[0].split("    static void ValidateFilterEvidence", 1)[0]
reference = source.split("    void Reference(", 1)[1].split("    // The exact pre-export", 1)[0]
fixture = r"""
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string>
using Json = nlohmann::json;
#define HRESULT_FROM_WIN32(x) (x)
enum { ERROR_REVISION_MISMATCH = 1, ERROR_ARITHMETIC_OVERFLOW, ERROR_BUSY, ERROR_TOO_MANY_OPEN_FILES };
namespace winrt { struct hresult_error { int code; explicit hresult_error(int c, const wchar_t* = nullptr): code(c) {} }; }
struct Fixture {
    static constexpr std::size_t MaxReferences = 4096;
    Json Value{{"Revision",std::uint64_t{9}}, {"Layer",{{"Phase","Ready"},{"Operation","Create"},{"References",Json::array()}}}};
    Json& Find(std::string const&) { return Value["Layer"]; }
    static std::string Id(std::string const& s) { return s; }
    static std::uint64_t Unsigned(Json const& v) { return v.get<std::uint64_t>(); }
    void Advance(__ADVANCE__
    void Reference(__REFERENCE__
};
int main() {
    Fixture fixture;
    auto attempt = [&](bool acquire,std::uint64_t rev,int code) {
        const auto old = fixture.Value;
        try { fixture.Reference("layer","owner",acquire,rev); }
        catch(winrt::hresult_error const& error) { assert(error.code==code && fixture.Value==old); return; }
        assert(false);
    };
    attempt(false,8,ERROR_REVISION_MISMATCH);
    fixture.Reference("layer","owner",true,9);
    assert(fixture.Value["Revision"]==10 && fixture.Find("layer")["References"].size()==1);
    attempt(true,9,ERROR_REVISION_MISMATCH);
    fixture.Reference("layer","owner",true,10);
    assert(fixture.Value["Revision"]==10);
    fixture.Reference("layer","owner",false,10);
    assert(fixture.Value["Revision"]==11 && fixture.Find("layer")["References"].empty());
    fixture.Reference("layer","owner",false,11);
    assert(fixture.Value["Revision"]==11);
    auto& refs = fixture.Find("layer")["References"];
    for (int i=0;i<4096;++i) refs.push_back(std::to_string(i));
    attempt(true,11,ERROR_TOO_MANY_OPEN_FILES);
    refs.clear();
    fixture.Value["Revision"]=UINT64_MAX;
    attempt(true,UINT64_MAX,ERROR_ARITHMETIC_OVERFLOW);
    fixture.Find("layer")["Operation"]="AttachStorageFilter";
    attempt(false,UINT64_MAX,ERROR_BUSY);
}
"""
compiler = shutil.which("cl") or shutil.which("g++") or shutil.which("clang++")
if not compiler:
    raise RuntimeError("A C++17 compiler is required")
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    cpp, exe = work / "test.cpp", work / "test.exe"
    cpp.write_text(fixture.replace("__ADVANCE__", advance).replace("__REFERENCE__", reference))
    include = args.json_include.resolve()
    if Path(compiler).stem.lower() == "cl":
        cmd = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", f"/I{include}", str(cpp), f"/Fe:{exe}"]
    else:
        cmd = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{include}", str(cpp), "-o", str(exe)]
    subprocess.run(cmd, cwd=work, check=True)
    subprocess.run([exe], cwd=work, check=True)
print("Protected layer reference transaction fixtures passed")
