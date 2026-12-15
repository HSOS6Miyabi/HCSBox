// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/LinuxNetworkdIPv4Transaction.h"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace NanaBox::LinuxNetworkdIPv4;
unsigned Checks = 0, Failures = 0;
void Check(bool yes, char const* msg)
{ ++Checks; if (!yes) { ++Failures; std::cerr << "FAIL: " << msg << '\n'; } }
template<class F> bool Throws(F f)
{ try { f(); } catch (std::exception const&) { return true; } return false; }
int main()
{
    char temp[] = "/tmp/hcs-networkd-fixture-XXXXXX";
    auto path = mkdtemp(temp);
    if (!path) return 2;
    struct Cleanup {
        char const* Path;
        ~Cleanup() { std::error_code e; std::filesystem::remove_all(Path, e); }
    } cleanup{path};
    Fd dir(open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dir.Value < 0) return 2;
    Intent dhcp{"SystemdNetworkd", "Persistent", "021122334455", "Dhcp", {}, {}, 0, {}};
    Intent fixed{"SystemdNetworkd", "Persistent", "021122334455", "Static", "192.168.7.2", "192.168.7.1", 24, {"1.1.1.1"}};
    auto p = Build(dhcp), s = Build(fixed);
    Check(p.Contents.find("MACAddress=02:11:22:33:44:55\n") != std::string::npos &&
        p.Contents.find("DHCP=ipv4\n") != std::string::npos && p.Filename == s.Filename, "DHCP has exact typed MAC match and same managed basename");
    Check(s.Contents.find("DHCP=no\nAddress=192.168.7.2/24\nGateway=192.168.7.1\nDNS=1.1.1.1\n") != std::string::npos, "static render is deterministic");
    auto bad = fixed; bad.Persistence = "Runtime";
    Check(Throws([&] { Build(bad); }), "existing runtime intent cannot implicitly authorize a persistent write");
    bad = fixed; bad.Backend = "Unknown";
    Check(Throws([&] { Build(bad); }), "unknown manager rejected");
    bad = fixed; bad.Mac = "../../evil";
    Check(Throws([&] { Build(bad); }), "MAC cannot inject a path");
    bad = fixed; bad.Gateway = "192.168.7.1\nDNS=8.8.8.8";
    Check(Throws([&] { Build(bad); }), "a typed literal cannot inject networkd settings");
    bad = fixed; bad.Dns.push_back("1.1.1.1");
    Check(Throws([&] { Build(bad); }), "duplicate DNS rejected");
    bad = fixed; bad.Address = "192.168.7.255";
    Check(Throws([&] { Build(bad); }), "broadcast address rejected");
    auto fake = p; fake.Filename = "../foreign.network";
    Check(Throws([&] { Read(dir.Value,fake); }) && Throws([&] { Publish(dir.Value,fake,fake.Contents,false); }),
        "invalid low-level caller cannot bypass deterministic managed filename");
    auto yes = [](auto const&, auto const&) { return true; };
    auto no = [](auto const&, auto const&) { return false; };
    Check(Throws([&] { Apply(dir.Value, dhcp, no, yes); }) && !Read(dir.Value, p), "manager mismatch never writes");
    unsigned observations = 0;
    Check(Throws([&] {
        Apply(dir.Value, dhcp, yes, [&](auto const&, auto const& file) { ++observations; return !file; });
    }) && !Read(dir.Value,p) && observations == 2, "failed first manager apply removes new file and verifies rollback");
    Apply(dir.Value, dhcp, yes, yes);
    Check(Read(dir.Value,p) == p.Contents, "successful first apply durably stores owned file with exact readback");
    observations = 0;
    Check(Throws([&] {
        Apply(dir.Value, fixed, yes, [&](auto const&, auto const& file) { ++observations; return file == p.Contents; });
    }) && Read(dir.Value,p) == p.Contents && observations == 2, "failed replacement atomically restores old owned file and verifies old state");
    Apply(dir.Value,fixed,yes,yes);
    Check(Read(dir.Value,s) == s.Contents, "successful replacement stores exact static output");
    bool rollbackUnknown = false;
    try { Apply(dir.Value, dhcp, yes, no); }
    catch (std::exception const& e) { rollbackUnknown = std::string_view(e.what()).find("rollback could not be verified") != std::string_view::npos; }
    Check(rollbackUnknown && Read(dir.Value,p) == s.Contents, "rollback state is not claimed when manager verification fails despite restored disk file");
    unlinkat(dir.Value, p.Filename.c_str(), 0);
    std::filesystem::path file = std::filesystem::path(path) / p.Filename;
    { std::ofstream out(file); out << "unrelated profile"; }
    Check(Throws([&] { Apply(dir.Value,dhcp,yes,yes); }) && std::filesystem::file_size(file) == 17, "foreign regular file untouched");
    std::filesystem::remove(file);
    auto outside = std::filesystem::path(path) / "independent.conf";
    { std::ofstream out(outside); out << "protected"; }
    std::filesystem::create_symlink(outside, file);
    Check(Throws([&] { Apply(dir.Value,dhcp,yes,yes); }) && std::filesystem::is_symlink(file) &&
        std::filesystem::file_size(outside) == 9, "symlink cannot redirect writes");
    std::filesystem::remove(file);
    std::filesystem::create_hard_link(outside,file);
    Check(Throws([&] { Apply(dir.Value,dhcp,yes,yes); }) && std::filesystem::hard_link_count(outside) == 2, "hard links cannot redirect writes");
    std::filesystem::remove(file);
    chmod(path, 0777);
    Check(Throws([&] { Apply(dir.Value,dhcp,yes,yes); }) && !std::filesystem::exists(file), "unprotected directory refuses writes");
    chmod(path, 0700);
    std::cout << "LinuxNetworkdIPv4Transaction: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
