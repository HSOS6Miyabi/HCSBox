"""Exercise source-extracted ordinary WinFsp manager lifecycle predicates off-host."""
import pathlib
import re
import subprocess
import tempfile

source = (pathlib.Path(__file__).resolve().parents[1] / "GuestTool" / "WindowsPlan9Mounts.h").read_text()
key = re.search(r"    auto LifecycleKey\(\) const \{[^\n]+\}", source).group()
prune = re.search(r"        auto retained=.*?        prune\(Errors\);prune\(Retry\);", source, re.S).group()
gate = re.search(r"if\((!Wanted\(share\)[^\n]+)\) continue;", source).group(1)
assert "Errors.find(share.LifecycleKey())" in source
assert "Retry[p.Share.LifecycleKey()]=now+" in source

cpp = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>
struct Share {
    std::string Name;
    std::wstring WideName;
    std::uint32_t Port;
    bool ReadOnly, AutoMount;
""" + key + r"""
};
struct Process { struct Share Share; };
int main() {
    Share original{"share",L"share",41700,true,true};
    Share replaced{"share",L"share",41701,true,true};
    using LifecycleKey=decltype(original.LifecycleKey());
    std::map<LifecycleKey,std::string> Errors;
    std::map<LifecycleKey,int> Retry;
    std::vector<Share> Shares;
    std::vector<Process*> Processes;
    auto sync=[&] {
""" + prune + r"""
    };
    auto Wanted=[](Share const& s){return s.AutoMount;};
    auto FindProcess=[&](std::wstring const& name) {
        return std::find_if(Processes.begin(),Processes.end(),[&](auto p){return p->Share.WideName==name;});
    };
    auto eligible=[&](Share const& share) {
        int now=10, starts=0;
        return !(""" + gate + r""");
    };
    const auto old=original.LifecycleKey(), next=replaced.LifecycleKey();
    Errors[old]="old failure"; Retry[old]=25;
    Shares={original}; sync(); sync();
    assert(Errors.at(old)=="old failure" && Retry.at(old)==25 && !eligible(original));
    Process live{original}; Processes={&live}; Shares={replaced}; sync();
    assert(Errors.count(old) && !Errors.count(next) && !eligible(replaced));
    Processes.clear(); sync();
    assert(!Errors.count(old) && !Retry.count(old) && eligible(replaced));
}
"""
with tempfile.TemporaryDirectory(prefix="hcsbox-winfsp-lifecycle-") as work:
    work = pathlib.Path(work)
    (work / "fixture.cpp").write_text(cpp)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "fixture.cpp", "-o", "fixture"], cwd=work, check=True)
    subprocess.run([work / "fixture"], cwd=work, check=True)
print("PASS: WinFsp lifecycle error and retry stay with the exact share")
