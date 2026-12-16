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
# Test the real layer and sandbox reference publication; HCS absence and
# provider cleanup precede this code, and HCN uses a separate journal.
container_references = management.split("inline void References(", 1)[1].split(
    "    ContainerOptions::UpdateNetworkingLease(", 1
)[0]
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
    bool ReadDenied=false, SandboxReadDenied=false;
    unsigned SandboxReads=0, SandboxProofs=0, SandboxWrites=0;
    Json Sandbox;
    Json Dependencies{{"Children",Json::array()}};
    Catalog Read() const {
        if (ReadDenied) throw winrt::hresult_error(ERROR_BUSY);
        return Durable;
    }
    void Publish(Catalog const& catalog) { Durable=catalog; ++Writes; }
};
}
namespace WcowSandbox {
using HcsLayers::Store;
struct Proof {};
Json Read(Store& store,std::string const& id) {
    assert(id=="sandbox");
    ++store.SandboxReads;
    if(store.SandboxReadDenied)throw winrt::hresult_error(ERROR_BUSY);
    return store.Sandbox;
}
Proof ReadProof(Store& store,std::string const& id) {
    ++store.SandboxProofs;auto row=Read(store,id);
    if(row.is_null()||row.at("Phase")!="Ready"||!row.at("Pending").is_null())throw winrt::hresult_error(ERROR_BUSY);
    return {};
}
void Reference(Store& store,Proof const&,std::string const& consumer,bool acquire) {
    auto const& refs=store.Sandbox.at("References");
    if((!refs.empty()&&refs!=Json::array({consumer}))||!store.Sandbox.at("Grant").is_null())
        throw winrt::hresult_error(ERROR_BUSY);
    store.Sandbox["References"]=acquire?Json::array({consumer}):Json::array();
    ++store.SandboxWrites;
}
}
namespace HostedSystems {
struct Dependencies {
    Json SnapshotData;
    static Dependencies Read(HcsLayers::Store& store){return {store.Dependencies};}
    Json const& Snapshot() const {return SnapshotData;}
};
}
std::string Id(Json const& raw) {
    if(!raw.is_string()||raw.get_ref<std::string const&>().empty())throw winrt::hresult_error(ERROR_BUSY);
    return raw.get<std::string>();
}
struct HcsContainerConfiguration {
    std::vector<std::string> Ids;
    std::string WritableLayerId;
    std::string SandboxId{};
    bool IsHosted() const {return !SandboxId.empty();}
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
void HostedDeleteAfterSandboxRelease() {
    using HcsLayers::Store;
    HcsContainerConfiguration config{{},"","sandbox"};
    auto row=[](char const* phase,Json refs=Json::array(),Json grant=nullptr) {
        return Json{{"Phase",phase},{"Pending",nullptr},{"References",std::move(refs)},{"Grant",std::move(grant)}};
    };
    auto release=[&](Store& store){References(store,config,"registration",false,"owner",{});};
    auto acquire=[&](Store& store){References(store,config,"registration",true,"owner",{});};
    auto rejects=[](auto const& fn){try{fn();return false;}catch(winrt::hresult_error const&){return true;}};
    // A crash after the final reference was removed but before the container
    // tombstone can leave the sandbox reused, deleting, deleted or absent.
    for(Json state: {row("Deleted"),row("Deleting"),
                     row("Ready",Json::array({"next-owner"})),Json(nullptr)})
    {
        Store store;store.Sandbox=state;
        release(store);
        assert(store.SandboxReads==1&&store.SandboxProofs==0&&store.SandboxWrites==0&&store.Sandbox==state);
    }
    Store owned;owned.Sandbox=row("Ready",Json::array({"registration"}));
    release(owned);
    assert(owned.SandboxProofs==1&&owned.SandboxWrites==1&&owned.Sandbox.at("References").empty());
    release(owned);
    assert(owned.SandboxProofs==1&&owned.SandboxWrites==1);
    for(Json state: {row("Deleted",Json::array({"registration"})),
                     row("Ready",Json::array({"registration"}),Json{{"Phase","Granted"}}),
                     row("Ready",Json::array({123}))})
    {
        Store store;store.Sandbox=state;
        assert(rejects([&]{release(store);})&&store.SandboxWrites==0&&store.Sandbox==state);
    }
    Store denied;denied.SandboxReadDenied=true;
    assert(rejects([&]{release(denied);})&&denied.SandboxWrites==0);
    Store deleted;deleted.Sandbox=row("Deleted");
    assert(rejects([&]{acquire(deleted);})&&deleted.SandboxProofs==1&&deleted.SandboxWrites==0);
    Store mapped;mapped.Sandbox=row("Ready",Json::array({"active-mount"}));
    mapped.Dependencies["Children"].push_back({{"ChildId","registration"},{"Phase","Live"},{"MountReceiptId","active-mount"}});
    acquire(mapped);
    assert(mapped.SandboxProofs==1&&mapped.SandboxWrites==0&&mapped.Sandbox.at("References")==Json::array({"active-mount"}));
}
int main() {
    ExistingReferenceChecks();
    HostedReleasePublication();
    HostedDeleteAfterSandboxRelease();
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
print("Protected layer reference, hosted release and late Delete recovery fixtures passed")
