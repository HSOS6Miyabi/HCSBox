#pragma once

#include <Windows.h>
#include <bcrypt.h>
#include <winrt/base.h>
#include <filesystem>
#include <string>
#include <stdexcept>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace NanaBoxSsh
{
    inline bool ValidTarget(std::string const& target)
    {
        constexpr char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        auto at = target.find('@');
        if (!at || at > 32 || target.size() > at + 254) return false;
        auto user = target.substr(0, at);
        auto host = target.substr(at + 1);
        const std::string alnum = std::string(letters) + "0123456789";
        if (user.find_first_not_of(alnum + "_-") != std::string::npos || user.front() == '-' ||
            host.find_first_not_of(alnum + ".-") != std::string::npos) return false;
        bool numeric = host.find_first_not_of("0123456789.") == std::string::npos;
        unsigned parts = 0;
        for (size_t begin = 0;;)
        {
            auto end = host.find('.', begin);
            auto label = host.substr(begin, end - begin);
            if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
            if (numeric && (label.size() > 3 || (label.size() > 1 && label.front() == '0') ||
                std::stoi(label) > 255)) return false;
            ++parts;
            if (end == std::string::npos) break;
            begin = end + 1;
        }
        return !numeric || parts == 4;
    }

    // This literal is single-quoted for the login shell. Only the digest is appended.
    inline constexpr wchar_t Installer[] = LR"PY(
import hashlib, json, os, subprocess, sys, tempfile, fcntl, stat
from pathlib import Path

os.umask(0o077)
os.environ.clear()
os.environ["PATH"] = "/usr/sbin:/usr/bin:/sbin:/bin"
config = Path("/etc/nanabox-guest")

def require(ok):
    if not ok:
        sys.exit(42)

def read(name):
    path = config / name
    for item in [path] + list(path.parents):
        info = item.lstat()
        require(info.st_uid == 0 and not info.st_mode & 0o022)
        if item == path:
            require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1)
        else:
            require(stat.S_ISDIR(info.st_mode))
    return path.read_text().strip()

def options():
    args = ["--backend", "systemd"]
    if not os.path.lexists(str(config)):
        return args
    require(read("owner") == "NanaBox.GuestServices.v1" and read("backend") == "systemd")
    services = json.loads(read("services.json"))
    require(services.pop("Version") == 1 and services["Core"].pop("Enabled") is True)
    for section, key, flag in (
        ("Core", "FileExchange", "--enable-file-exchange"),
        ("Core", "AllowClockSet", "--allow-clock-set"),
        ("Core", "CheckpointQuiesce", "--allow-checkpoint-quiesce"),
        ("Core", "AllowShutdown", "--allow-shutdown"),
        ("Core", "AllowGpuManagement", "--allow-gpu-management"),
        ("Core", "AllowCacheReclaim", "--allow-cache-reclaim"),
        ("Network", "Enabled", "--enable-network"),
        ("Filesystem", "Enabled", "--enable-guest-filesystem"),
        ("Filesystem", "AllowWrite", "--allow-guest-filesystem-write"),
        ("Plan9", "Enabled", "--enable-plan9")):
        value = services[section].pop(key, False)
        require(type(value) is bool)
        if value:
            args.append(flag)
    require(services == {"Core": {}, "Network": {}, "Filesystem": {}, "Plan9": {}})
    return args

require(os.geteuid() == 0)
with tempfile.TemporaryDirectory(prefix=".nanabox-", dir="/root") as work:
    data = sys.stdin.buffer.read(32 * 1024 * 1024 + 1)
    if hashlib.sha256(data).hexdigest() != sys.argv[1]:
        sys.exit(41)
    lock = os.open("/run/nanabox-guest-maintenance.lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    args = options()
    subprocess.run(["tar", "--no-same-owner", "--no-same-permissions", "-xzf", "-"],
                   cwd=work, input=data, check=True, timeout=60)
    result = subprocess.run(["/bin/sh", "./InstallLinuxGuestPackage.sh"] + args,
                            cwd=work, stdin=subprocess.DEVNULL, timeout=180)
    if result.returncode:
        sys.exit(43)
)PY";
}

// The caller supplies the release asset already authenticated by GuestPackageFetch.
// Pin it against writes and use the same file handle for hashing and SSH stdin.
inline void InstallGuestPackageSsh(std::filesystem::path const& package, std::string const& target)
{
    if (!NanaBoxSsh::ValidTarget(target)) throw std::invalid_argument("Expected user@hostname or user@IPv4");
    SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
    winrt::handle input(CreateFileW(package.c_str(), GENERIC_READ, FILE_SHARE_READ, &security,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!input || !GetFileInformationByHandle(input.get(), &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || info.nFileSizeHigh ||
        !info.nFileSizeLow || info.nFileSizeLow > 32u * 1024 * 1024)
        throw std::runtime_error("Invalid Linux guest package");
    std::vector<BYTE> data(info.nFileSizeLow);
    BYTE hash[32]{};
    DWORD count = 0;
    if (!ReadFile(input.get(), data.data(), info.nFileSizeLow, &count, nullptr) || count != info.nFileSizeLow ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), count, hash, sizeof(hash)) < 0 ||
        !SetFilePointerEx(input.get(), LARGE_INTEGER{}, nullptr, FILE_BEGIN))
        throw std::runtime_error("Cannot hash Linux guest package");

    wchar_t system[MAX_PATH]{};
    auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) throw std::runtime_error("Cannot locate Windows system directory");
    auto ssh = std::filesystem::path(system) / L"OpenSSH" / L"ssh.exe";
    std::wstring command = L"\"" + ssh.wstring() + L"\" -F none -T -a -x -o BatchMode=yes"
        L" -o PreferredAuthentications=publickey -o StrictHostKeyChecking=yes -o UpdateHostKeys=no"
        L" -o ConnectTimeout=15 -o ServerAliveInterval=15 -o ServerAliveCountMax=2 -- ";
    command.append(target.begin(), target.end());
    command += L" \"if [ $(id -u) = 0 ]; then set --; else set -- sudo -n --; fi; exec $@ /usr/bin/python3 -I -c '";
    for (auto ch : NanaBoxSsh::Installer)
    {
        if (!ch) break;
        if (ch == L'"') command += L'\\';
        command += ch;
    }
    command += L"' ";
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (BYTE byte : hash)
    {
        command += hex[byte >> 4];
        command += hex[byte & 15];
    }
    command += L'"';

    winrt::handle sink(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, 0, nullptr));
    if (!sink) winrt::throw_last_error();
    HANDLE handles[]{ input.get(), sink.get() };
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<BYTE> buffer(bytes);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    winrt::check_bool(InitializeProcThreadAttributeList(attributes, 1, 0, &bytes));
    struct Cleanup
    {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~Cleanup() { DeleteProcThreadAttributeList(list); }
    } cleanup{ attributes };
    winrt::check_bool(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handles, sizeof(handles), nullptr, nullptr));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.get();
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = sink.get();
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(ssh.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, ssh.parent_path().c_str(),
        &startup.StartupInfo, &child))
        throw std::runtime_error("Cannot start Windows OpenSSH client");
    winrt::handle process(child.hProcess), thread(child.hThread);
    if (WaitForSingleObject(process.get(), 300000) != WAIT_OBJECT_0)
    {
        TerminateProcess(process.get(), ERROR_TIMEOUT);
        WaitForSingleObject(process.get(), 5000);
        throw std::runtime_error("SSH installation timed out. Check guest state before retrying");
    }
    DWORD code = 0;
    winrt::check_bool(GetExitCodeProcess(process.get(), &code));
    if (code == 255) throw std::runtime_error("SSH failed. Check connectivity, known_hosts and public key authentication");
    if (code == 41) throw std::runtime_error("Guest package SHA-256 mismatch");
    if (code == 42) throw std::runtime_error("Cannot preserve guest service configuration");
    if (code == 43) throw std::runtime_error("Linux guest package installer failed");
    if (code) throw std::runtime_error("SSH bootstrap failed. Check sudo -n, Python 3, tar and systemd. Exit " + std::to_string(code));
}
