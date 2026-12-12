#pragma once

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

// The caller owns a fresh root-only staging directory outside the bundle.
// systemd runs the worker in its own unit so replacing GuestTool cannot kill it.
inline void LaunchGuestPackageMaintenance(bool uninstall, std::filesystem::path archive)
{
    const auto directory = archive.parent_path();
    const auto worker = directory / "maintenance.py";
    try
    {
        if (!archive.is_absolute() || archive.string().find_first_of("$%\r\n") != std::string::npos ||
            access("/usr/bin/python3", X_OK) != 0)
            throw std::runtime_error("Invalid maintenance path or missing Python 3.");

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
import sys
import tarfile
import time

archive = Path(sys.argv[2])
work = archive.parent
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
    services = json.loads(trusted(config / 'services.json').read_text(encoding='utf8'))
    require(services['Version'] == 1 and services['Core']['Enabled'] is True)
    options = ['--backend', 'systemd']
    for section, key, flag in (
        ('Core', 'FileExchange', '--enable-file-exchange'),
        ('Core', 'AllowClockSet', '--allow-clock-set'),
        ('Core', 'CheckpointQuiesce', '--allow-checkpoint-quiesce'),
        ('Core', 'AllowShutdown', '--allow-shutdown'),
        ('Core', 'AllowGpuManagement', '--allow-gpu-management'),
        ('Core', 'AllowCacheReclaim', '--allow-cache-reclaim'),
        ('Network', 'Enabled', '--enable-network'),
        ('Filesystem', 'Enabled', '--enable-guest-filesystem'),
        ('Filesystem', 'AllowWrite', '--allow-guest-filesystem-write'),
        ('Plan9', 'Enabled', '--enable-plan9')):
        value = services[section].get(key, False)
        require(type(value) is bool)
        if value:
            options.append(flag)
    return options

result = 'Failed'
try:
    lock = os.open('/run/nanabox-guest-maintenance.lock', os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    require(trusted(config / 'owner').read_text().strip() == 'NanaBox.GuestServices.v1')
    require(trusted(config / 'backend').read_text().strip() == 'systemd')
    if sys.argv[1] == 'uninstall':
        script = trusted(Path('/opt/nanabox-gns/uninstall-guest-package'))
        command = ['/bin/sh', str(script)]
    else:
        require(sys.argv[1] == 'upgrade')
        unpack()
        command = ['/bin/sh', str(package / 'InstallLinuxGuestPackage.sh')] + install_options()
    # Allow the calling service to send the acceptance reply before it stops.
    time.sleep(1)
    subprocess.check_call(command)
    result = 'Success'
finally:
    shutil.rmtree(str(package), ignore_errors=True)
    for item in (archive, Path(__file__)):
        try:
            item.unlink()
        except OSError:
            pass
    temporary = work / 'result.tmp'
    temporary.write_text(result, encoding='ascii')
    temporary.replace(work / 'result.txt')
)PY";
        file.close();

        const auto child = fork();
        if (child == 0)
        {
            execl("/usr/bin/systemd-run", "systemd-run", "--quiet",
                "/usr/bin/python3", "-I",
                worker.c_str(), uninstall ? "uninstall" : "upgrade", archive.c_str(),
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
