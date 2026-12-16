#pragma once

#include "GuestMaintenanceQueryPolicy.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <string_view>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

inline constexpr const char* GuestMaintenanceUnit =
    "/etc/systemd/system/nanabox-guest-maintenance@.service";

inline bool GuestMaintenanceTrustedFile(const char* path, bool executable = false)
{
    struct stat info{};
    return lstat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == 0 &&
        info.st_nlink == 1 && !(info.st_mode & 0022) &&
        (!executable || access(path, X_OK) == 0);
}

inline std::string GuestMaintenanceRead(const char* path)
{
    if (!GuestMaintenanceTrustedFile(path)) return {};
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    return line;
}

inline constexpr std::string_view GuestMaintenanceTemplate = R"UNIT(# Managed by NanaBox Guest Services v1
[Unit]
Description=NanaBox guest package maintenance (%i)
After=local-fs.target
[Service]
Type=oneshot
ExecStart=/usr/bin/python3 -I /var/lib/nanabox-gns/NanaBoxMaintenance-%i/maintenance.py
User=root
UMask=0077
TimeoutStartSec=infinity
)UNIT";

inline bool GuestMaintenanceTemplateMatches(const char* path)
{
    // Use one bounded, non-following handle. Do not open a FIFO for a
    // blocking read or treat a matching first-line owner marker as a unit.
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct Close { int fd; ~Close() { close(fd); } } closeFile{fd};
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != 0 ||
        info.st_nlink != 1 || (info.st_mode & 0022) ||
        info.st_size != static_cast<off_t>(GuestMaintenanceTemplate.size())) return false;
    std::array<char, GuestMaintenanceTemplate.size() + 1> bytes{};
    std::size_t readBytes = 0;
    while (readBytes < bytes.size())
    {
        auto count = read(fd, bytes.data() + readBytes, bytes.size() - readBytes);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return false;
        if (!count) break;
        readBytes += static_cast<std::size_t>(count);
    }
    return std::string_view(bytes.data(), readBytes) == GuestMaintenanceTemplate;
}

inline const char* GuestPackageMaintenanceUnavailable()
{
    if (GuestMaintenanceRead("/etc/nanabox-guest/owner") != "NanaBox.GuestServices.v1" ||
        GuestMaintenanceRead("/etc/nanabox-guest/backend") != "systemd")
        return "UnsupportedInstall";
    if (access("/usr/bin/python3", X_OK) != 0)
        return "PythonMissing";
    struct stat manager{};
    if ((access("/usr/bin/systemctl", X_OK) != 0 && access("/bin/systemctl", X_OK) != 0) ||
        access("/run/systemd/system", X_OK) != 0 ||
        lstat("/run/systemd/private", &manager) != 0 || !S_ISSOCK(manager.st_mode) ||
        manager.st_uid != 0)
        return "ManagerUnavailable";
    if (!GuestMaintenanceTemplateMatches(GuestMaintenanceUnit))
        return "MaintenanceUnitMissing";
    if (!GuestMaintenanceTrustedFile("/etc/nanabox-guest/services.json") ||
        !GuestMaintenanceTrustedFile("/opt/nanabox-gns/uninstall-guest-package", true))
        return "InstalledFilesInvalid";
    return nullptr;
}

inline bool GuestMaintenanceEffectiveProperties(std::string_view output)
{
    unsigned seen = 0;
    while (!output.empty())
    {
        const auto end = output.find('\n');
        if (end == std::string_view::npos) return false;
        const auto line = output.substr(0, end);
        output.remove_prefix(end + 1);
        unsigned flag = 0;
        if (line == "LoadState=loaded") flag = 1;
        else if (line == "FragmentPath=/etc/systemd/system/nanabox-guest-maintenance@.service") flag = 2;
        else if (line == "DropInPaths=") flag = 4;
        else if (line == "NeedDaemonReload=no") flag = 8;
        if (!flag || (seen & flag)) return false;
        seen |= flag;
    }
    return seen == 15;
}

inline bool GuestMaintenanceEffectiveUnit(std::string const& unit)
{
    int pipeEnds[2]{};
    if (pipe2(pipeEnds, O_CLOEXEC) != 0) return false;
    char const* arguments[]{"systemctl", "--system", "--no-pager", "--all",
        "--property=LoadState,FragmentPath,DropInPaths,NeedDaemonReload", "show", "--", unit.c_str(), nullptr};
    char const* environment[]{"PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL=C", nullptr};
    const auto child = fork();
    if (child == 0)
    {
        close(pipeEnds[0]);
        if (pipeEnds[1] == STDOUT_FILENO)
        {
            if (fcntl(STDOUT_FILENO, F_SETFD, 0) < 0) _exit(127);
        }
        else
        {
            if (dup2(pipeEnds[1], STDOUT_FILENO) < 0) _exit(127);
            close(pipeEnds[1]);
        }
        close(STDERR_FILENO);
        execve("/usr/bin/systemctl", const_cast<char* const*>(arguments), const_cast<char* const*>(environment));
        if (errno == ENOENT)
            execve("/bin/systemctl", const_cast<char* const*>(arguments), const_cast<char* const*>(environment));
        _exit(127);
    }
    close(pipeEnds[1]);
    struct Reader { int fd; ~Reader() { close(fd); } } reader{pipeEnds[0]};
    if (child < 0) return false;
    struct Process
    {
        pid_t id;
        ~Process()
        {
            if (id <= 0) return;
            kill(id, SIGKILL);
            while (waitpid(id, nullptr, 0) < 0 && errno == EINTR) {}
        }
    } process{child};
    using Clock=std::chrono::steady_clock;
    const auto deadline=Clock::now()+std::chrono::seconds(3);
    std::array<char,1024> buffer{};
    std::size_t count=0;
    bool complete=false;
    while (Clock::now()<deadline)
    {
        if (complete)
        {
            int status=0;
            auto ret=waitpid(child,&status,WNOHANG);
            if (ret==child)
            {
                process.id=0;
                return WIFEXITED(status) && WEXITSTATUS(status)==0 &&
                    GuestMaintenanceEffectiveProperties(std::string_view(buffer.data(),count));
            }
            if (ret<0 && errno!=EINTR) { process.id=0; return false; }
            poll(nullptr,0,10);
            continue;
        }
        pollfd item{reader.fd,POLLIN,0};
        auto ret=poll(&item,1,100);
        if (ret<0 && errno!=EINTR) return false;
        if (ret<=0) continue;
        if (!(item.revents & (POLLIN|POLLHUP))) return false;
        auto got=read(reader.fd,buffer.data()+count,buffer.size()-count);
        if (got<0 && errno==EINTR) continue;
        if (got<0) return false;
        if (!got) complete=true;
        else count+=static_cast<std::size_t>(got);
        if (count==buffer.size()) return false;
    }
    return false;
}

inline const char* GuestPackageMaintenanceQueryUnavailable()
{
    // Read the effective template via a fixed, syntactically valid instance.
    // This is not a start, and the real job instance is checked again at launch.
    return NanaBox::GuestMaintenanceQueryPolicy::Unavailable(GuestPackageMaintenanceUnavailable,
        [](const char* unit){return GuestMaintenanceEffectiveUnit(unit);});
}

// The caller owns a fresh root-only staging directory outside the bundle.
// systemd runs the worker in its own unit so replacing GuestTool cannot kill it.
inline void LaunchGuestPackageMaintenance(bool uninstall, std::filesystem::path archive)
{
    const auto directory = archive.parent_path();
    const auto worker = directory / "maintenance.py";
    try
    {
        if (auto reason = GuestPackageMaintenanceUnavailable())
            throw std::runtime_error(reason);
        const auto instance = directory.filename().string();
        constexpr auto prefix = "NanaBoxMaintenance-";
        if (directory.parent_path() != "/var/lib/nanabox-gns" ||
            instance.size() != 51 || instance.compare(0, 19, prefix) != 0 ||
            instance.find_first_not_of("0123456789abcdef", 19) != std::string::npos)
            throw std::runtime_error("Invalid guest package staging directory.");
        const auto unit = "nanabox-guest-maintenance@" + instance.substr(19) + ".service";

        std::ofstream request(directory / "operation", std::ios::binary);
        request << (uninstall ? "uninstall" : "upgrade");
        request.close();
        if (!request) throw std::runtime_error("Cannot write guest package request.");

        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(worker, std::ios::binary);
        file << R"PY(import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import tarfile
import time
import sys
import tempfile

work = Path(__file__).parent
archive = work / 'package.tar.gz'
operation = work / 'operation'
package = work / 'package'
config = Path('/etc/nanabox-guest')
os.environ['PATH'] = '/usr/sbin:/usr/bin:/sbin:/bin'

def require(ok):
    if not ok:
        raise ValueError('Invalid guest package or installation')

def trusted(path):
    for item in [path] + list(path.parents):
        info = item.lstat()
        require(info.st_uid == 0 and not info.st_mode & 0o022)
        if item == path:
            require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1)
        else:
            require(stat.S_ISDIR(info.st_mode))
    return path

def unpack():
    package.mkdir(mode=0o700)
    files = {}
    seen = set()
    remaining = 512 * 1024 * 1024
    with tarfile.open(str(trusted(archive)), 'r|gz') as source:
        for member in source:
            name = member.name
            if name.startswith('./'):
                name = name[2:]
            require(name not in seen and len(seen) < 4096)
            seen.add(name)
            if member.isdir():
                require(name in ('.', 'bin', 'licenses') and member.size == 0)
                continue
            require(member.type in (tarfile.REGTYPE, tarfile.AREGTYPE) and
                    member.sparse is None and 0 <= member.size <= remaining)
            require(re.fullmatch(r'(?:(?:bin|licenses)/)?[A-Za-z0-9._@-]+', name)
                    and name.split('/')[-1] not in ('.', '..'))
            remaining -= member.size
            target = package / name
            target.parent.mkdir(mode=0o700, exist_ok=True)
            digest = hashlib.sha256()
            with source.extractfile(member) as data, target.open('xb') as output:
                for block in iter(lambda: data.read(65536), b''):
                    digest.update(block)
                    output.write(block)
                require(output.tell() == member.size)
            target.chmod(0o700 if name.startswith('bin/') else 0o600)
            files[name] = (member.size, digest.hexdigest())

    require(files.pop('SHA256SUMS')[0] <= 2**20 and files['package.json'][0] <= 2**20)
    sums = ''.join(files[name][1] + '  ' + name + '\n' for name in sorted(files))
    require((package / 'SHA256SUMS').read_bytes() == sums.encode('ascii'))
    files.pop('package.json')
    manifest = json.loads((package / 'package.json').read_text(encoding='utf8'))
    arch = {'x86_64':'amd64', 'amd64':'amd64', 'aarch64':'arm64', 'arm64':'arm64'}[platform.machine()]
    require(manifest['Version'] == 1 and manifest['Architecture'] == arch and
            manifest['Linkage'] == 'static-musl-and-cgo0' and
            (package / 'architecture.txt').read_bytes() == (arch + '\n').encode())
    require('InstallLinuxGuestPackage.sh' in files)
    for entry in manifest['Files']:
        require(files.pop(entry['Name']) == (entry['Size'], entry['SHA256']))
    require(not files)

def install_options():
    # Do not rewrite an installation with settings we cannot represent.
    def unique_fields(pairs):
        fields = {}
        for key, value in pairs:
            if key in fields:
                raise ValueError('Duplicate installed guest service setting')
            fields[key] = value
        return fields
    services = json.loads(trusted(config / 'services.json').read_text(encoding='utf8'),
                          object_pairs_hook=unique_fields)
    fields = (
        ('Core', 'FileExchange', '--enable-file-exchange'),
        ('Core', 'AllowClockSet', '--allow-clock-set'),
        ('Core', 'CheckpointQuiesce', '--allow-checkpoint-quiesce'),
        ('Core', 'AllowShutdown', '--allow-shutdown'),
        ('Core', 'AllowGpuManagement', '--allow-gpu-management'),
        ('Core', 'AllowCacheReclaim', '--allow-cache-reclaim'),
        ('Network', 'Enabled', '--enable-network'),
        ('Filesystem', 'Enabled', '--enable-guest-filesystem'),
        ('Filesystem', 'AllowWrite', '--allow-guest-filesystem-write'),
        ('Plan9', 'Enabled', '--enable-plan9'))
    allowed = {'Core': {'Enabled'}, 'Network': set(), 'Filesystem': set(), 'Plan9': set()}
    for section, key, _ in fields:
        allowed[section].add(key)
    if (type(services) is not dict or set(services) != {'Version', *allowed}
            or type(services['Version']) is not int or services['Version'] != 1):
        raise ValueError('Unsupported installed guest service settings')
    for section, keys in allowed.items():
        values = services[section]
        if type(values) is not dict or set(values) - keys or any(type(x) is not bool for x in values.values()):
            raise ValueError('Unsupported installed guest service settings')
    if (services['Core'].get('Enabled') is not True or
            (services['Filesystem'].get('AllowWrite', False) and not services['Filesystem'].get('Enabled', False))):
        raise ValueError('Inconsistent installed guest service settings')
    options = ['--backend', 'systemd']
    for section, key, flag in fields:
        if services[section].get(key, False):
            options.append(flag)
    return options

bundle_unit = 'nanabox-guest-bundle.service'
systemctl = shutil.which('systemctl')

def upgrade(command):
    # Preserve exact bytes and permissions of the managed installation and
    # the compatibility files the installer can edit. Never snapshot user data.
    owned = [config / name for name in ('owner', 'backend', 'services.json', 'install-state.json')]
    owned += [Path('/opt/nanabox-gns') / name for name in (
        'nanabox-guest-tool', 'nanabox-guest-supervisor', 'nanabox-guest-files',
        'nanabox-plan9', 'nanabox-guest-service', 'uninstall-guest-package',
        'gpu-environment-compatibility.sh')]
    owned += [Path('/etc/systemd/system') / name for name in (
        bundle_unit, 'nanabox-guest-maintenance@.service')]
    owned += [Path(name) for name in ('/etc/profile', '/etc/ld.so.conf')]
    before = []
    saved = work / 'rollback'
    saved.mkdir(mode=0o700)
    for index, path in enumerate(owned):
        snapshot = saved / str(index)
        try:
            trusted(path)
        except FileNotFoundError:
            snapshot = None
        else:
            group = path.stat().st_gid
            shutil.copy2(path, snapshot)
            os.chown(snapshot, 0, group)
        before.append((path, snapshot))
    active = subprocess.check_output([systemctl, 'show', '--property=ActiveState', bundle_unit])
    require(active == b'ActiveState=active\n')
    enabled = subprocess.run([systemctl, 'is-enabled', bundle_unit], stdout=subprocess.PIPE)
    require(enabled.stdout in (b'enabled\n', b'disabled\n'))
    was_disabled = enabled.stdout == b'disabled\n'
    try:
        subprocess.check_call(command)
        if was_disabled:
            subprocess.check_call([systemctl, 'disable', bundle_unit])
    except subprocess.CalledProcessError:
        subprocess.check_call([systemctl, 'stop', bundle_unit])
        for path, snapshot in before:
            if snapshot is None:
                if path.exists() or path.is_symlink():
                    trusted(path).unlink()
                continue
            with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.nanabox-rollback-', delete=False) as stream:
                temporary = Path(stream.name)
            try:
                os.chown(temporary, 0, snapshot.stat().st_gid)
                shutil.copy2(snapshot, temporary)
                temporary.replace(path)
            finally:
                if temporary.exists():
                    temporary.unlink()
        subprocess.check_call([systemctl, 'daemon-reload'])
        subprocess.check_call([systemctl, 'disable' if was_disabled else 'enable', bundle_unit])
        subprocess.check_call([systemctl, 'start', bundle_unit])
        print('Guest Tool upgrade failed; previous bundle restored.', file=sys.stderr)
        shutil.rmtree(saved, ignore_errors=True)
        raise
    else:
        shutil.rmtree(saved, ignore_errors=True)

def publish_result(work, result):
    # The receipt reader also requires these two immutable identity markers.
    for name in ('owner', 'receipt-v1'):
        with trusted(work / name).open('rb') as marker:
            os.fsync(marker.fileno())
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=work, prefix='.result-', delete=False) as output:
            temporary = Path(output.name)
            output.write(result.encode('ascii'))
            output.flush()
            os.fsync(output.fileno())
        temporary.replace(work / 'result.txt')
        for directory in (work, work.parent):
            descriptor = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            try:
                os.fsync(descriptor)
            finally:
                os.close(descriptor)
    finally:
        if temporary is not None:
            try:
                temporary.unlink()
            except FileNotFoundError:
                pass

result = 'Failed'
try:
    lock = os.open('/run/nanabox-guest-maintenance.lock', os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    require(trusted(config / 'owner').read_text().strip() == 'NanaBox.GuestServices.v1')
    require(trusted(config / 'backend').read_text().strip() == 'systemd')
    require(re.fullmatch(r'NanaBoxMaintenance-[0-9a-f]{32}', work.name))
    require(trusted(work / 'owner').read_text() == 'NanaBox.GuestPackage.' + work.name[19:])
    requested = trusted(operation).read_text()
    if requested == 'uninstall':
        script = trusted(Path('/opt/nanabox-gns/uninstall-guest-package'))
        command = ['/bin/sh', str(script)]
    else:
        require(requested == 'upgrade')
        unpack()
        command = ['/bin/sh', str(package / 'InstallLinuxGuestPackage.sh')] + install_options()
    # Allow the calling service to send the acceptance reply before it stops.
    time.sleep(1)
    if requested == 'upgrade':
        upgrade(command)
    else:
        subprocess.check_call(command)
    result = 'Success'
finally:
    # Leave diagnostic inputs in place if the exact result cannot be recorded.
    publish_result(work, result)
    shutil.rmtree(str(package), ignore_errors=True)
    for item in (archive, operation, Path(__file__)):
        try:
            item.unlink()
        except OSError:
            pass
)PY";
        file.close();

        if (!GuestMaintenanceEffectiveUnit(unit))
            throw std::runtime_error("Cannot verify the running systemd maintenance definition.");
        const auto child = fork();
        if (child == 0)
        {
            execl("/usr/bin/systemctl", "systemctl", "--no-block", "start", unit.c_str(),
                static_cast<char*>(nullptr));
            if (errno == ENOENT)
                execl("/bin/systemctl", "systemctl", "--no-block", "start", unit.c_str(),
                    static_cast<char*>(nullptr));
            _exit(127);
        }
        if (child < 0)
            throw std::runtime_error("Cannot fork guest package launcher.");
        int status = 0;
        while (waitpid(child, &status, 0) < 0)
            if (errno != EINTR)
                throw std::runtime_error("Cannot wait for guest package launcher.");
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            throw std::runtime_error("Cannot start guest package maintenance unit.");
    }
    catch (...)
    {
        std::ofstream(directory / "result.txt") << "Failed";
        throw;
    }
}
