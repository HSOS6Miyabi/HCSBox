#include "GuestTool/GuestLinuxGpuDependencyGraph.h"
#include <iostream>
#include <map>
#include <string>
#include <vector>

using Json = nlohmann::json;
using NanaBox::GuestLinux::GpuLibraries::DiagnoseLiveDependencies;
static int Checks=0, Failures=0;
static void Check(bool condition, char const* label) {
    ++Checks; if(!condition) { ++Failures; std::cerr << "FAIL: " << label << "\n"; }
}
static Json Library(std::string path, std::vector<std::string> needed={},
                    bool loadable=true, bool arch=true, bool trusted=true, bool stable=true) {
    Json names=Json::array(); for(auto const& name:needed) names.push_back(name);
    return Json{{"Path",path},{"ResolvedPath",path},{"Needed",names},
        {"LoadableElf",loadable},{"MachineMatchesGuest",arch},
        {"ObservationTrusted",trusted},{"StableObservation",stable}};
}
static bool HasError(Json const& r, std::string const& needle) {
    for(auto const& e:r.at("Errors")) if(e.value("Error",std::string()).find(needle)!=std::string::npos) return true;
    return false;
}
int main() {
    // Transitive lookup reports the actual missing edge and its requester.
    {
        auto root=Library("/trusted/root.so",{"libmid.so"});
        auto mid=Library("/usr/lib/wsl/lib/libmid.so",{"libmissing.so"});
        Json roots=Json::array({root});
        auto observe=[&](std::string const& path)->Json { return path=="/usr/lib/wsl/lib/libmid.so"?mid:Library(path,{},false,false,false,false); };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Missing").size()==1,"transitive missing dependency recorded");
        Check(r.at("Missing").at(0).at("Requester")=="/usr/lib/wsl/lib/libmid.so","transitive missing preserves requester path");
        Check(r.at("Missing").at(0).at("Needed")=="libmissing.so","transitive missing preserves dependency name");
        Check(!r.at("StaticCandidateClosureVerified").get<bool>(),"transitive missing prevents closure success");
    }
    // Exactly 128 records are retained; the next unique candidate trips the record bound.
    {
        std::vector<std::string> needed; std::map<std::string,Json> observed;
        for(int i=0;i<128;++i) {
            auto name="lib"+std::to_string(i)+".so"; needed.push_back(name);
            observed.emplace("/usr/lib/wsl/lib/"+name,Library("/usr/lib/wsl/lib/"+name));
        }
        Json roots=Json::array({Library("/trusted/root.so",needed)});
        auto observe=[&](std::string const& path)->Json { auto it=observed.find(path); return it==observed.end()?Library(path,{},false,false,false,false):it->second; };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Files").size()==128,"record cap retains 128 unique files");
        Check(r.value("RecordLimitExceeded",false),"129th record reports record-limit flag");
        Check(HasError(r,"record bound"),"129th record reports bound error");
        Check(!r.at("StaticCandidateClosureVerified").get<bool>(),"record bound prevents closure success");
    }
    // The request cap is 512; request 513 aborts before any further observation.
    {
        std::vector<std::string> needed; for(int i=0;i<513;++i) needed.push_back("libmissing"+std::to_string(i)+".so");
        Json roots=Json::array({Library("/trusted/root.so",needed)}); std::size_t observations=0;
        auto observe=[&](std::string const& path)->Json { ++observations; return Library(path,{},false,false,false,false); };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Missing").size()==512,"request cap records first 512 missing edges");
        Check(HasError(r,"scan bound"),"request 513 reports scan-bound error");
        Check(observations==512*9,"request 513 stops before observing another search path");
        Check(!r.at("StaticCandidateClosureVerified").get<bool>(),"request bound prevents closure success");
    }
    // Repeated names are cached and a root<->dependency cycle terminates by resolved path.
    {
        auto root=Library("/trusted/root.so",{"liba.so","liba.so"});
        auto a=Library("/usr/lib/wsl/lib/liba.so",{"libroot.so"});
        std::map<std::string,int> calls;
        auto observe=[&](std::string const& path)->Json { ++calls[path];
            if(path=="/usr/lib/wsl/lib/liba.so") return a;
            if(path=="/usr/lib/wsl/lib/libroot.so") return root;
            return Library(path,{},false,false,false,false);
        };
        Json roots=Json::array({root}); auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Files").size()==2,"dependency cycle retains each resolved file once");
        Check(r.at("Resolutions").size()==3,"duplicate and cyclic edges are resolved");
        Check(calls["/usr/lib/wsl/lib/liba.so"]==1,"duplicate needed name uses cache");
        Check(r.at("StaticCandidateClosureVerified").get<bool>(),"trusted cycle closes successfully");
    }
    // Each of the four acceptance predicates is required for root records and candidates.
    {
        Json roots=Json::array({
            Library("/bad/unloadable.so",{},false,true,true,true),
            Library("/bad/wrongarch.so",{},true,false,true,true),
            Library("/bad/untrusted.so",{},true,true,false,true),
            Library("/bad/unstable.so",{},true,true,true,false)});
        auto never=[&](std::string const& path)->Json { return Library(path,{},false,false,false,false); };
        auto r=DiagnoseLiveDependencies(roots,never);
        Check(r.at("Files").empty(),"invalid roots are all rejected");
        Check(r.at("Errors").size()==5,"four invalid roots plus empty-root diagnostic are reported");
        Check(!r.at("StaticCandidateClosureVerified").get<bool>(),"invalid roots cannot pass closure");

        std::vector<std::pair<std::string,Json>> candidates={
            {"libunloadable.so",Library("/untrusted/libunloadable.so",{},false,true,true,true)},
            {"libwrongarch.so",Library("/untrusted/libwrongarch.so",{},true,false,true,true)},
            {"libuntrusted.so",Library("/untrusted/libuntrusted.so",{},true,true,false,true)},
            {"libunstable.so",Library("/untrusted/libunstable.so",{},true,true,true,false)}};
        for(auto const& [name,candidate]:candidates) {
            Json one=Json::array({Library("/trusted/root-"+name,{name})});
            auto observe=[&](std::string const& path)->Json { return path=="/usr/lib/wsl/lib/"+name?candidate:Library(path,{},false,false,false,false); };
            auto rejected=DiagnoseLiveDependencies(one,observe);
            Check(rejected.at("Missing").size()==1,"invalid dependency candidate recorded as missing");
            Check(rejected.at("Files").size()==1,"invalid dependency candidate not added to graph");
            Check(!rejected.at("StaticCandidateClosureVerified").get<bool>(),"invalid dependency candidate cannot pass closure");
        }
    }
    // A null observer result behaves as an absent candidate without throwing.
    {
        Json roots=Json::array({Library("/trusted/root.so",{"libabsent.so"})});
        auto observe=[&](std::string const&)->Json { return Json(); };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Missing").size()==1,"null observer result is handled as a missing candidate");
        Check(!r.at("StaticCandidateClosureVerified").get<bool>(),"null observer result cannot pass closure");
    }    // Absolute DT_NEEDED names must never reach the injected observer.
    {
        auto root=Library("/trusted/root.so",{"/usr/lib/wsl/lib/libabsolute.so"});
        Json roots=Json::array({root}); std::size_t observations=0;
        auto observe=[&](std::string const&)->Json { ++observations; return Library("/usr/lib/wsl/lib/libabsolute.so"); };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(observations==0,"absolute DT_NEEDED bypasses all candidate observation");
        Check(r.at("Missing").size()==1,"absolute DT_NEEDED is reported unresolved");
        Check(r.at("Missing").at(0).at("Needed")=="/usr/lib/wsl/lib/libabsolute.so","absolute dependency remains visible in report");
    }
    // Ordinary protected-copy trust is accepted without the mount-specific field.
    {
        auto root=Library("/protected-copy/root.so",{"libcopydep.so"});
        auto copied=Library("/usr/lib/wsl/lib/libcopydep.so");
        Check(!root.contains("TrustedManagedReadOnlyMount"),"fixture uses generic observation trust, no mount-only marker");
        Json roots=Json::array({root});
        auto observe=[&](std::string const& path)->Json { return path=="/usr/lib/wsl/lib/libcopydep.so"?copied:Library(path,{},false,false,false,false); };
        auto r=DiagnoseLiveDependencies(roots,observe);
        Check(r.at("Files").size()==2,"trusted protected-copy candidate accepted");
        Check(r.at("StaticCandidateClosureVerified").get<bool>(),"trusted protected-copy graph closes");
        Check(!r.at("GpuWorkloadTested").get<bool>(),"static closure does not claim a GPU workload");
    }
    std::cout << "Live GPU dependency graph fixture: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}



\r\n