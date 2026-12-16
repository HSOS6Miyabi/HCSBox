#!/bin/sh
# Build in a musl C++17 environment. The resulting guest package is offline.
set -eu
output=
licenses=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --output) shift; [ "$#" -gt 0 ] || exit 2; output=$1 ;;
        --license-directory) shift; [ "$#" -gt 0 ] || exit 2; licenses=$1 ;;
        *) echo 'Use --output DIRECTORY [--license-directory DIRECTORY].' >&2; exit 2 ;;
    esac
    shift
done
[ -n "$output" ] || { echo 'Choose a fresh output directory.' >&2; exit 2; }
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repository=$(dirname -- "$source_dir")
for tool in g++ go python3 readelf sha256sum; do command -v "$tool" >/dev/null || { echo "Missing build dependency: $tool" >&2; exit 1; }; done
# Refuse a wrong executable or an older local Go before creating the
# output tree or compiling C++. The version probe cannot download a toolchain.
go_version=$(GOTOOLCHAIN=local GO111MODULE=off GOWORK=off GOENV=off go env GOVERSION 2>/dev/null) || {
    echo 'A local Go toolchain is required; the go command did not report GOVERSION.' >&2
    exit 1
}
python3 - "$source_dir/FilesystemServer/go.mod" "$go_version" <<'PY'
import pathlib, re, sys
module = pathlib.Path(sys.argv[1]).read_text(encoding='utf-8')
required = re.search(r'^go[ \t]+([0-9]+)\.([0-9]+)(?:\.([0-9]+))?[ \t]*(?://[^\n]*)?$', module, re.M)
actual = re.fullmatch(r'go([0-9]+)\.([0-9]+)(?:\.([0-9]+))?', sys.argv[2])
def number(version):
    return tuple(int(part or 0) for part in version.groups())
if not required or not actual or number(actual) < number(required):
    raise SystemExit('Use a local Go release at least as new as the FilesystemServer go.mod requirement.')
PY
case "$(uname -m)" in
    x86_64|amd64) architecture=amd64; baseline='-march=x86-64 -mtune=generic' ;;
    aarch64|arm64) architecture=arm64; baseline='-march=armv8-a' ;;
    *) echo 'Build natively for Linux amd64 or arm64.' >&2; exit 1 ;;
esac
macros=$(printf '#include <features.h>\n' | g++ -dM -E -x c++ -)
if printf '%s\n' "$macros" | grep -Eq '__GLIBC__|__UCLIBC__|__BIONIC__'; then
    echo 'Use the musl build environment; guest packages must not inherit the builder glibc ABI.' >&2; exit 1
fi
python3 - "$output" <<'PY'
import pathlib, sys
target=pathlib.Path(sys.argv[1]).absolute()
for parent in [target,*target.parents]:
    if parent.is_symlink(): raise SystemExit('Package output cannot traverse links')
if target.exists() and (not target.is_dir() or any(target.iterdir())): raise SystemExit('Use a fresh empty package output')
target.mkdir(parents=True,exist_ok=True)
(target/'bin').mkdir()
(target/'licenses').mkdir()
PY
output=$(CDPATH= cd -- "$output" && pwd)
cd "$source_dir"
# Relative source names and prefix maps keep developer build paths out of ELF
# diagnostics. No -march=native or architecture-specific host tuning is used.
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s GuestTool.cpp -lcrypto -o "$output/bin/nanabox-guest-tool"
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s GuestServiceSupervisor.cpp -o "$output/bin/nanabox-guest-supervisor"
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s Plan9.cpp -o "$output/bin/nanabox-plan9"
(
    cd FilesystemServer
    # Build from this repository's module, not a caller workspace or -modfile.
    # Nonempty whitespace makes GOFLAGS empty without falling back to GOENV.
    # Keep both Go targets at the same CPU baselines as the C++ tools.
    CGO_ENABLED=0 GOOS=linux GOARCH="$architecture" GOAMD64=v1 GOARM64=v8.0 GOWORK=off GOTOOLCHAIN=local GOFLAGS=' ' \
        go build -mod=readonly -trimpath -ldflags='-s -w' -o "$output/bin/nanabox-guest-files" .
)
# A malformed or wrong-architecture file must not acquire a package
# Architecture/Linkage witness simply because grep found no dependencies.
python3 - "$output" "$architecture" <<'PY'
import os, pathlib, struct, subprocess, sys

root = pathlib.Path(sys.argv[1]) / 'bin'
machine = {'amd64':62, 'arm64':183}[sys.argv[2]]
env = dict(os.environ, LC_ALL='C')
for name in ('nanabox-guest-tool', 'nanabox-guest-supervisor', 'nanabox-plan9', 'nanabox-guest-files'):
    path = root / name
    with path.open('rb') as image:
        header = image.read(64)
    if (len(header) != 64 or header[:7] != b'\x7fELF\x02\x01\x01'
            or struct.unpack_from('<H', header, 16)[0] not in (2, 3)
            or struct.unpack_from('<H', header, 18)[0] != machine):
        raise SystemExit(f'{name}: expected a native 64-bit ELF executable for the package architecture')
    for option, marker in (('-l', b'INTERP'), ('-d', b'NEEDED')):
        report = subprocess.run(['readelf', option, str(path)], env=env, capture_output=True)
        if report.returncode != 0 or report.stderr or (option == '-l' and b'\n  LOAD' not in report.stdout):
            raise SystemExit(f'{name}: unable to verify ELF linkage metadata')
        if marker in report.stdout:
            raise SystemExit(f'{name}: package executable requires an interpreter or shared library')
PY
cp "$source_dir/InstallLinuxGuestPackage.sh" "$output/InstallLinuxGuestPackage.sh"
cp "$source_dir/UninstallLinuxGuestPackage.sh" "$output/UninstallLinuxGuestPackage.sh"
cp "$source_dir/GuestGpuEnvironmentCompatibility.sh" "$output/GuestGpuEnvironmentCompatibility.sh"
cp "$source_dir/nanabox-guest-service.sh" "$output/nanabox-guest-service.sh"
cp "$repository/License.md" "$output/License.md"
cp "$repository/Documents/GuestFilesystemThirdPartyNotices.md" "$output/GuestFilesystemThirdPartyNotices.md"
cp "$repository/Documents/LinuxGuestCompatibility.md" "$output/LinuxGuestCompatibility.md"
cp "$repository/Documents/LinuxGuestLifecycle.md" "$output/LinuxGuestLifecycle.md"
cp "$repository/Documents/GpuGuestDeployment.md" "$output/GpuGuestDeployment.md"
cp "$repository/Documents/LinuxGuestInstallation.example.json" "$output/LinuxGuestInstallation.example.json"
# Optional caller-supplied notices are ordinary data; only filesystem safety is checked.
if [ -n "$licenses" ]; then
    python3 - "$licenses" "$output/licenses" <<'PY'
import os, pathlib, re, stat, sys
root=pathlib.Path(sys.argv[1]).absolute(); destination=pathlib.Path(sys.argv[2])
if not root.is_dir() or any(p.is_symlink() for p in [root,*root.parents]):
    raise SystemExit('Optional notices cannot traverse links')
for path in root.iterdir():
    if not re.fullmatch(r'[A-Za-z0-9._@-]+',path.name):
        raise SystemExit('Unsafe optional notice filename')
    descriptor=os.open(path,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
    with os.fdopen(descriptor,'rb') as source:
        before=os.fstat(source.fileno())
        if not stat.S_ISREG(before.st_mode) or before.st_nlink!=1 or before.st_size>1024*1024:
            raise SystemExit('Optional notices must be bounded regular files without links')
        data=source.read(1024*1024+1)
        after=os.fstat(source.fileno())
        if len(data)>1024*1024 or (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns,before.st_ctime_ns)!=(after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns,after.st_ctime_ns):
            raise SystemExit('Optional notice changed during copy')
    with (destination/path.name).open('xb') as target:
        target.write(data)
PY
fi
printf '%s\n' "$architecture" > "$output/architecture.txt"
python3 - "$output" "$architecture" <<'PY'
import hashlib, json, pathlib, stat, sys
root=pathlib.Path(sys.argv[1]); entries=[]
for item in sorted(root.rglob('*')):
    if item.is_symlink(): raise SystemExit('Links cannot be packaged')
    if item.is_dir(): continue
    if not stat.S_ISREG(item.stat().st_mode): raise SystemExit('Only regular package files are allowed')
    name=item.relative_to(root).as_posix()
    if '\n' in name or '\r' in name or any(part in ('','..','.') for part in pathlib.PurePosixPath(name).parts): raise SystemExit('Invalid package name')
    entries.append({'Name':name,'Size':item.stat().st_size,'SHA256':hashlib.sha256(item.read_bytes()).hexdigest()})
(root/'package.json').write_text(json.dumps({'Version':1,'Architecture':sys.argv[2],'Linkage':'static-musl-and-cgo0','Files':entries},indent=2)+'\n',encoding='utf-8')
names=[e['Name'] for e in entries]+['package.json']
with (root/'SHA256SUMS').open('w',encoding='ascii',newline='\n') as output:
    for name in sorted(names): output.write(hashlib.sha256((root/name).read_bytes()).hexdigest()+'  '+name+'\n')
PY
printf 'Offline Linux guest package: %s\n' "$output"
