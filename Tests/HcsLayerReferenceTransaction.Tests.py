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
management = (root / "NanaBox/HcsContainerManagement.h").read_text(encoding="utf-8-sig")
# Test the real registration-to-layer publication; sandbox and HCN have
# separate journals and are deliberately outside this in-memory fixture.
container_references = management.split("inline void References(", 1)[1].split("    if(configuration.IsHosted())", 1)[0]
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
enum { ERROR_REVISION_MISMATCH = 1, ERROR_ARITHMETIC_OVERFLOW, ERROR_BUSY, ERROR_TOO_MANY_OPEN_FILES };
namespace winrt { struct hresult_error { int code; explicit hresult_error(int c, const wchar_t* = nullptr): code(c) {} }; }
struct Fixture {
    static constexpr std::size_t MaxReferences = 4096;
    Json Value{{"Revision",std::uint64_t{9}}, {"Layers",Json::array({
        {{"Id","layer"},{"Phase","Ready"},{"Operation","Create"},{"References",Json::array()}}
    })}};
    Json& Find(std::string const& id) {
        for (auto& layer : Value.at("Layers")) if (layer.at("Id")==id) return layer;
        throw winrt::hresult_error(ERROR_BUSY);
    }
    Json const& Snapshot() const { return Value; }
    static std::string Id(std::string const& s) { return s; }
    static std::uint64_t Unsigned(Json const& v) { return v.get<std::uint64_t>(); }
    void Advance(__ADVANCE__
    void Reference(__REFERENCE__
};
namespace HcsLayers {
using Catalog = Fixture;
inline std::uint64_t Unsigned(Json const& v) { return Fixture::Unsigned(v); }
struct Store {
    Catalog Durable;
    unsigned Writes=0;
    bool ReadDenied=false;
    Catalog Read() const {
        if (ReadDenied) throw winrt::hresult_error(ERROR_BUSY);
        return Durable;
    }
    void Publish(Catalog const& catalog) { Durable=catalog; ++Writes; }
};
}
struct HcsContainerConfiguration {
    std::vector<std::string> Ids;
    std::string WritableLayerId;
    auto const& Resources() const { return Ids; }
};
inline void References(__CONTAINER_REFERENCES__
    (void)owner; (void)allowedContainers;
}
void ExistingReferenceChecks() {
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
void HostedReleasePublication() {
    HcsLayers::Store store;
    HcsContainerConfiguration config{{"layer","next"},{}};
    store.Durable.Find("layer")["References"]=Json::array({"registration","retired","other"});
    store.Durable.Value["Layers"].push_back(
        {{"Id","next"},{"Phase","Ready"},{"Operation","Create"},{"References",Json::array({"retired","other"})}});
    // Host cleanup publishes lower-level mount removal after the outer
    // dispatcher has already inspected the registration's layer set.
    auto admitted=store.Read();
    auto provider=admitted;
    provider.Reference("layer","retired",false,9);
    provider.Reference("next","retired",false,10);
    store.Publish(provider);
    References(store,config,"registration",true,"owner",{});
    assert(store.Durable.Find("layer").at("References")==Json::array({"registration","other"}));
    assert(store.Durable.Find("next").at("References")==Json::array({"other","registration"}));
    assert(store.Durable.Snapshot().at("Revision")==12);
    References(store,config,"registration",false,"owner",{});
    auto deleted=store.Durable.Snapshot();
    assert(store.Durable.Find("layer").at("References")==Json::array({"other"}));
    assert(store.Durable.Find("next").at("References")==Json::array({"other"}));
    assert(deleted.at("Revision")==14);
    auto writes=store.Writes;
    References(store,config,"registration",false,"owner",{});
    assert(store.Durable.Snapshot()==deleted && store.Writes==writes);
    auto rejects_without_publication = [&](HcsContainerConfiguration const& requested) {
        try { References(store,requested,"registration",true,"owner",{}); }
        catch(winrt::hresult_error const&) {
            assert(store.Durable.Snapshot()==deleted && store.Writes==writes);
            return;
        }
        assert(false);
    };
    // Staged changes to earlier immutable layers must not publish if the
    // latest writable layer owner conflicts or the catalog cannot be read.
    rejects_without_publication({{"layer","next"},"next"});
    store.ReadDenied=true;
    rejects_without_publication(config);
}
int main() {
    ExistingReferenceChecks();
    HostedReleasePublication();
}
"""
compiler = shutil.which("cl") or shutil.which("g++") or shutil.which("clang++")
if not compiler:
    raise RuntimeError("A C++17 compiler is required")
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    cpp, exe = work / "test.cpp", work / "test.exe"
    cpp.write_text(fixture.replace("__ADVANCE__", advance).replace("__REFERENCE__", reference)
                   .replace("__CONTAINER_REFERENCES__", container_references))
    include = args.json_include.resolve()
    if Path(compiler).stem.lower() == "cl":
        cmd = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", f"/I{include}", str(cpp), f"/Fe:{exe}"]
    else:
        cmd = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{include}", str(cpp), "-o", str(exe)]
    subprocess.run(cmd, cwd=work, check=True)
    subprocess.run([exe], cwd=work, check=True)
print("Protected layer reference and hosted release publication fixtures passed")
