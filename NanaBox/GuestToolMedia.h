#pragma once

#include <windows.h>
#include "GuestSetupMedia.h"
#include "../GuestTool/LinuxGuestDesktopInstaller.h"
#include <sddl.h>
#include <memory>
#pragma comment(lib, "advapi32.lib")
#include <imapi2fs.h>
#include <shlwapi.h>
#include <winrt/base.h>
#include <filesystem>
#include <string>
#include <array>
#include <new>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "oleaut32.lib")

// The caller initializes COM and passes the exact release bytes checked by
// FetchGuestPackage. No executable is opened or executed by the host.
inline bool CreateGuestToolMedia(std::filesystem::path const& package,
    std::filesystem::path const& iso, std::string const& verifiedRelease)
{
    if (verifiedRelease.empty() || verifiedRelease.size() > 32u * 1024 * 1024)
        throw winrt::hresult_invalid_argument();
    const auto name = package.filename();
    const bool arm64Setup = name == L"WindowsGuestSetup-arm64.zip";
    const bool standalone = arm64Setup || name == L"WindowsGuestSetup-x64.zip";
    const bool windows = standalone || name == L"WindowsGuestTool-x64.zip";
    if (!windows && name != L"nanabox-linux-guest-amd64.tar.gz" &&
        name != L"nanabox-linux-guest-arm64.tar.gz")
        throw winrt::hresult_invalid_argument();

    winrt::com_ptr<IFileSystemImage> fs;
    winrt::check_hresult(CoCreateInstance(__uuidof(MsftFileSystemImage), nullptr,
        CLSCTX_INPROC_SERVER, __uuidof(IFileSystemImage), fs.put_void()));
    winrt::check_hresult(fs->put_FreeMediaBlocks(-1));
    winrt::check_hresult(fs->put_FileSystemsToCreate(
        static_cast<FsiFileSystems>(FsiFileSystemISO9660 | FsiFileSystemJoliet)));
    winrt::com_ptr<IFsiDirectoryItem> root;
    winrt::check_hresult(fs->get_Root(root.put()));

    auto add = [&](const wchar_t* path, IStream* stream)
    {
        BSTR label = SysAllocString(path);
        if (!label) throw std::bad_alloc();
        const HRESULT status = stream ? root->AddFile(label, stream) : fs->put_VolumeName(label);
        SysFreeString(label);
        winrt::check_hresult(status);
    };
    add(L"NANABOX", nullptr);
    auto addText = [&](const wchar_t* path, std::string text)
    {
        // Keep shell scripts LF-only even with a CRLF source checkout.
        std::string bytes;
        for (char c : text)
        {
            if (c == '\r') continue;
            if (windows && c == '\n') bytes += '\r';
            bytes += c;
        }
        winrt::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),
            static_cast<UINT>(bytes.size())));
        if (!stream) throw std::bad_alloc();
        add(path, stream.get());
    };
    auto addBytes = [&](wchar_t const* file, std::span<const unsigned char> bytes)
    {
        winrt::com_ptr<IStream> data;
        data.attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
        if (!data) throw std::bad_alloc();
        add(file, data.get());
    };
    std::span<const unsigned char> bytes(
        reinterpret_cast<unsigned char const*>(verifiedRelease.data()), verifiedRelease.size());
    if (!arm64Setup) addBytes(windows ? L"tools.zip" : L"tools.tgz", bytes);
    bool nativeLauncher = false;

    if (arm64Setup)
    {
        addBytes(L"HCSBoxGuestToolSetup.exe", NanaBox::GuestArm64SetupMember(bytes));
        addText(L"README.txt", winrt::to_string(std::wstring_view(
            L"Windows ARM64 only: Run HCSBoxGuestToolSetup.exe inside the guest. The native installer includes the core service.\n"
            L"仅限 Windows ARM64：请在客体内打开 HCSBoxGuestToolSetup.exe。原生安装器已包含核心服务。\n\n"
            L"If it declines a custom or legacy installation, use the trusted full Guest Tool distribution and native PowerShell 7 inside the guest.\n"
            L"如果安装器不支持自定义或旧版安装，请在客体内使用可信的完整客体工具包和原生 PowerShell 7。\n")));
        nativeLauncher = true;
    }
    else if (windows)
    {
        auto setup = NanaBox::GuestX64SetupMember(bytes, standalone);
        if (standalone && setup.empty())
            throw std::invalid_argument("The Windows setup package is missing its launcher.");
        if (standalone)
        {
            addBytes(L"HCSBoxGuestToolSetup.exe", setup);
            nativeLauncher = true;
        }
        addText(L"install.cmd", R"cmd(@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
if not exist "%ProgramFiles%\PowerShell\7\pwsh.exe" (
    echo Install PowerShell 7 x64 in its default location first.
    pause
    exit /b 1
)
rem Do not allow an inherited environment variable to shadow cmd status.
set "ERRORLEVEL="
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command "$ErrorActionPreference='Stop'; $p=Start-Process -FilePath (Join-Path $env:ProgramFiles 'PowerShell\7\pwsh.exe') -Verb RunAs -Wait -PassThru -ArgumentList ('-NoProfile -File '+[char]34+(Join-Path $PWD 'setup.ps1')+[char]34); exit $p.ExitCode"
set "NanaBoxSetupExit=%ERRORLEVEL%"
if not "%NanaBoxSetupExit%"=="0" (
    echo Installation failed or cancelled. Setup exit code: %NanaBoxSetupExit%.
    pause
    exit /b %NanaBoxSetupExit%
)
echo Installation complete. This launcher does not verify service readiness.
pause
exit /b 0
)cmd");
        addText(L"setup.ps1", winrt::to_string(std::wstring_view(LR"ps(#requires -Version 7.0
#requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$dir = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) ('NanaBox-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $dir | Out-Null
try {
    [IO.Compression.ZipFile]::ExtractToDirectory((Join-Path $PSScriptRoot 'tools.zip'), $dir)
    $installer = @(Get-ChildItem -LiteralPath $dir -Recurse -File -Filter InstallWindowsGuest.ps1)
    if ($installer.Count -ne 1) { throw 'Expected one Windows guest installer.' }
    $existing = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestTool' OR Name='NanaBoxGuestNetwork'"
    if ($existing) {
        & ($installer[0].FullName) -PreserveServiceArguments
    } else {
        & ($installer[0].FullName)
    }
} finally {
    try {
        Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop
    } catch {
        # Cleanup cannot change whether the installer itself succeeded.
        Write-Warning -WarningAction Continue ("Setup staging cleanup failed; review this folder manually: {0}.  安装暂存清理失败，请手动检查此目录。 {1}" -f $dir, $_.Exception.Message)
    }
}
)ps")));
        std::wstring instructions;
        if (nativeLauncher)
            instructions = L"Windows x64: Open HCSBoxGuestToolSetup.exe for a new installation. An update-capable launcher can update an eligible default installation; use the manual path if it declines.\n"
                L"Windows x64：首次安装请双击 HCSBoxGuestToolSetup.exe。新版安装器可更新符合条件的默认安装；若安装器拒绝，请使用下方手动方式。\n\n";
        instructions += L"Manual setup or update: Install PowerShell 7 x64 in its default location, then run install.cmd.\n"
            L"手动安装或更新：请先将 PowerShell 7 x64 安装到默认位置，再运行 install.cmd。\n";
        addText(L"README.txt", winrt::to_string(std::wstring_view(instructions)));
    }
    else
    {
        addText(L"Install-Guest-Tool.desktop", LinuxGuestDesktopEntry);
        addText(L"Install-Guest-Tool-Graphical.desktop", LinuxGuestGraphicalDesktopEntry);
        addText(L"launch-install.sh", LinuxGuestDesktopLauncher);
        addText(L"install.sh", R"sh(#!/bin/sh
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
unset TAR_OPTIONS
umask 077
[ "$(id -u)" = 0 ] || { echo 'Run sudo sh install.sh' >&2; exit 1; }
cd "$(dirname "$0")"
tmp=$(mktemp -d /root/nanabox.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
# Reject links and special files. tar also rejects parent traversal on extraction.
tar -tzvf tools.tgz > "$tmp/list"
if LC_ALL=C grep -q '^[^-d]' "$tmp/list"; then
    echo 'Unexpected archive entry' >&2
    exit 1
fi
mkdir "$tmp/pkg"
tar --no-same-owner --no-same-permissions -xzf tools.tgz -C "$tmp/pkg"
if [ -e /etc/nanabox-guest/owner ] || [ -e /etc/nanabox-guest/services.json ]; then
    # Only allow known switches derived from protected configuration.
    python3 -I - "$tmp/pkg/InstallLinuxGuestPackage.sh" <<'PY'
import json, os, stat, sys
from pathlib import Path
config = Path('/etc/nanabox-guest')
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


require(trusted(config / 'owner').read_text().strip() == 'NanaBox.GuestServices.v1')
backend = trusted(config / 'backend').read_text().strip()
require(backend in ('systemd', 'openrc', 'sysv', 'manual'))
def install_options():
    services = json.loads(trusted(config / 'services.json').read_text(encoding='utf8'))
    require(services['Version'] == 1 and services['Core']['Enabled'] is True)
    options = ['--backend', backend]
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

os.execv('/bin/sh', ['sh', sys.argv[1]] + install_options())
PY
else
    sh "$tmp/pkg/InstallLinuxGuestPackage.sh" "$@"
fi
)sh");
        addText(L"README.txt", winrt::to_string(
            L"Linux: Open Install HCSBox Guest Tool (Graphical) on desktops with Zenity and a graphical administrator prompt. Otherwise open Install HCSBox Guest Tool (Terminal).\n"
            L"Linux：如果桌面允许，请打开“安装 HCSBox 客体工具”并确认安装。\n"
            L"For headless or restricted desktops, open a terminal in the mounted DVD directory and run sudo sh install.sh. Upgrades require Python 3 and retain existing service options.\n"
            L"Linux：在已挂载的光盘目录中打开终端，运行 sudo sh install.sh。升级需要 Python 3，并保留现有服务选项。\n"));
    }

    winrt::com_ptr<IFileSystemImageResult> result;
    winrt::check_hresult(fs->CreateResultImage(result.put()));
    winrt::com_ptr<IStream> image;
    winrt::check_hresult(result->get_ImageStream(image.put()));
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    winrt::check_bool(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
    std::unique_ptr<void, decltype(&LocalFree)> cleanup(descriptor, LocalFree);
    SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE };
    winrt::handle output{ CreateFileW(iso.c_str(), GENERIC_WRITE | DELETE, 0,
        &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) };
    if (!output || output.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
    try
    {
        std::array<BYTE, 65536> buffer;
        for (;;)
        {
            ULONG count = 0;
            winrt::check_hresult(image->Read(buffer.data(), static_cast<ULONG>(buffer.size()), &count));
            if (!count) break;
            DWORD written = 0;
            winrt::check_bool(WriteFile(output.get(), buffer.data(), count, &written, nullptr));
            if (written != count) throw winrt::hresult_error(STG_E_WRITEFAULT);
        }
        winrt::check_bool(FlushFileBuffers(output.get()));
    }
    catch (...)
    {
        FILE_DISPOSITION_INFO disposition{ TRUE };
        SetFileInformationByHandle(output.get(), FileDispositionInfo, &disposition, sizeof(disposition));
        throw;
    }
    return nativeLauncher;
}
