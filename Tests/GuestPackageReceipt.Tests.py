"""Exercise the production receipt reader with isolated disposable job evidence."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#include "GuestTool/GuestPackageReceipt.h"
#include <cassert>

int main(int argc, char** argv)
{
    assert(argc == 2);
    namespace fs = std::filesystem;
    const fs::path root = argv[1];
    using namespace GuestPackageReceipt;
    const std::string id(32, 'a'), other(32, 'b');
    const auto job = root / ("NanaBoxMaintenance-" + id);
    const auto decoy = root / ("NanaBoxMaintenance-" + other);
    auto put = [](fs::path file, std::string value)
    {
        std::ofstream writer(file, std::ios::binary | std::ios::trunc);
        writer << value;
        writer.close();
        assert(writer);
    };
    auto inspect = [](fs::path const& path, bool directory)
    {
        auto type = fs::symlink_status(path).type();
        return type == (directory ? fs::file_type::directory : fs::file_type::regular);
    };
    auto read = [&](std::string candidate, std::string action = "Upgrade")
    {
        return Read(root, candidate, action, inspect);
    };
    assert(read("../receipt") == "Unknown");
    assert(read(id, "Commit") == "Unknown");
    assert(Read(root, id, "Upgrade", [](fs::path const&, bool) { return false; }) == "Unknown");
    assert(!fs::exists(job));
    fs::create_directory(decoy);
    put(decoy / "owner", "NanaBox.GuestPackage." + other);
    put(decoy / "receipt-v1", Marker(other, "Upgrade"));
    put(decoy / "result.txt", "Success");
    assert(read(other) == "Success");
    assert(read(id) == "Unknown"); // A different successful job proves nothing.
    fs::create_directory_symlink(decoy, job);
    assert(read(id) == "Unknown");
    fs::remove(job);
    fs::create_directory(job);
    put(job / "owner", "NanaBox.GuestPackage." + other);
    put(job / "receipt-v1", Marker(id, "Upgrade"));
    put(job / "result.txt", "Success");
    assert(read(id) == "Unknown"); // Wrong owner.
    put(job / "owner", "NanaBox.GuestPackage." + id);
    fs::remove(job / "receipt-v1");
    assert(read(id) == "Unknown"); // Pre-receipt jobs cannot claim an exact result.
    put(job / "receipt-v1", Marker(id, "Upgrade"));
    assert(read(id, "Uninstall") == "Unknown");
    assert(read(id) == "Success");
    for (auto bytes : {"", "Fail", "Success\n", "Pending"})
    {
        put(job / "result.txt", bytes);
        assert(read(id) == "Unknown");
    }
    put(job / "result.txt", std::string("Success\0Failed", 14));
    assert(read(id) == "Unknown");
    put(job / "result.txt", "Failed");
    assert(read(id) == "Failed");
    fs::remove(job / "result.txt");
    assert(read(id) == "Unknown");
    fs::create_symlink(decoy / "result.txt", job / "result.txt");
    assert(read(id) == "Unknown");
    fs::remove(job / "result.txt");
    fs::create_directory(job / "result.txt");
    assert(read(id) == "Unknown");
    assert(fs::is_directory(job / "result.txt"));
}
'''

with tempfile.TemporaryDirectory(prefix="guest-package-receipt-") as temp:
    work = Path(temp)
    source = work / "receipt.cpp"
    source.write_text(FIXTURE, encoding="utf-8")
    binary = work / "receipt"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                    "-Werror", "-I", str(ROOT), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(work)], check=True)
print("Guest package exact receipt fixtures passed")
