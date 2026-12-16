#pragma once
#include "GuestMaintenanceShellImage.h"
#include "WindowsGuestToolRegistrationProbe.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <windows.h>

namespace NanaBox::GuestToolMaintenanceShell
{
    // Pin the exact non-reparse leaf while probing and, in the existing
    // launcher, until CreateProcessW returns. The path policy is unchanged.
    struct WindowsProbe
    {
        std::filesystem::path Path;
        HANDLE File = INVALID_HANDLE_VALUE;
        char const* Reason = "PowerShellMissing";

        WindowsProbe()
        {
            wchar_t programFiles[32768];
            const DWORD length = GetEnvironmentVariableW(L"ProgramFiles", programFiles, 32768);
            if (!length || length >= 32768) return;
            Path = std::filesystem::path(programFiles) / L"PowerShell\\7\\pwsh.exe";
            if (!Path.is_absolute()) { Reason="PowerShellIncompatible"; return; }
            File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (File == INVALID_HANDLE_VALUE)
            {
                auto const error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                    Reason="PowerShellIncompatible";
                return;
            }
            Reason="PowerShellIncompatible";
            BY_HANDLE_FILE_INFORMATION info{};
            if (GetFileType(File) != FILE_TYPE_DISK || !GetFileInformationByHandle(File,&info) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) return;
            auto size = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
            if (IsX64Executable(size,[&](std::uint32_t offset,unsigned char* data,std::size_t count)
            {
                LARGE_INTEGER position{};
                position.QuadPart=offset;
                DWORD received=0;
                return SetFilePointerEx(File,position,nullptr,FILE_BEGIN) &&
                    ReadFile(File,data,static_cast<DWORD>(count),&received,nullptr) && received==count;
            })) Reason=nullptr;
        }
        ~WindowsProbe() { if (File!=INVALID_HANDLE_VALUE) CloseHandle(File); }
        WindowsProbe(WindowsProbe const&)=delete;
        WindowsProbe& operator=(WindowsProbe const&)=delete;
    };
}

// Only the trusted host can supply a package. The inner manifest checks
// consistency, not publisher identity. The caller owns a fresh SYSTEM-only
// directory and has already verified the complete archive digest.
inline void LaunchGuestPackageMaintenance(bool uninstall, std::filesystem::path archive)
{
    namespace fs = std::filesystem;
    const auto directory = archive.parent_path();
    if (!directory.is_absolute()) throw std::invalid_argument("Expected absolute maintenance directory");
    try
    {
        const NanaBox::GuestToolMaintenanceShell::WindowsProbe probe;
        if (probe.Reason) throw std::runtime_error(probe.Reason);
        auto const& shell = probe.Path;
        const auto input = directory / L"package.zip";
        if (!uninstall && archive != input) fs::rename(archive, input);
        const auto worker = directory / L"maintain.ps1";
        std::ofstream script;
        script.exceptions(std::ios::badbit | std::ios::failbit);
        script.open(worker, std::ios::binary);
        script << R"NBPS(param([switch]$Uninstall)
$ErrorActionPreference = 'Stop'
$result = 'Failed'
$zipPath = Join-Path $PSScriptRoot 'package.zip'
$stage = Join-Path $PSScriptRoot 'stage'
try {
    $installed = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox GuestTool'
    if ($Uninstall) {
        $remove = Join-Path $installed 'UninstallWindowsGuest.ps1'
        foreach ($path in @($installed,$remove)) {
            if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw 'Linked uninstall path'
            }
        }
        & $remove
    } else {
        if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString() -ne 'X64') {
            throw 'Expected an x64 guest'
        }
        $payload = @('InstallWindowsGuest.ps1','UninstallWindowsGuest.ps1','nanabox-guest-tool.exe',
            'nanabox-gpu.exe','InstallWindowsGpuTool.ps1','UninstallWindowsGpuTool.ps1','README.md')
        $allowed = $payload + @('package.json','package-verification.json','SHA256SUMS')
        $seen = @{}
        New-Item -ItemType Directory -Path $stage | Out-Null
        $zip = [IO.Compression.ZipFile]::OpenRead($zipPath)
        try {
            $buffer = [byte[]]::new(65536)
            $remaining = 64MB
            foreach ($entry in $zip.Entries) {
                $name = $entry.FullName
                if ($name -cnotin $allowed -or $seen.ContainsKey($name) -or
                    $entry.Length -le 0 -or $entry.Length -gt $remaining -or
                    ($name -eq 'package.json' -and $entry.Length -gt 64KB)) {
                    throw 'Unexpected archive entry'
                }
                $seen[$name] = $entry.Length
                $remaining -= $entry.Length
                $source = $entry.Open()
                try {
                    $dest = [IO.File]::Open((Join-Path $stage $name),[IO.FileMode]::CreateNew)
                    try {
                        while (($count = $source.Read($buffer,0,$buffer.Length)) -gt 0) {
                            if ($dest.Length + $count -gt $entry.Length) { throw 'Oversized entry' }
                            $dest.Write($buffer,0,$count)
                        }
                        if ($dest.Length -ne $entry.Length) { throw 'Truncated entry' }
                    } finally { $dest.Dispose() }
                } finally { $source.Dispose() }
            }
        } finally { $zip.Dispose() }
        $manifest = Get-Content -LiteralPath (Join-Path $stage 'package.json') -Raw | ConvertFrom-Json -Depth 8
        if ($manifest.Version -ne 1 -or $manifest.Architecture -cne 'x64' -or
            $manifest.Package -cnotmatch '^WindowsGuestTool-[A-Za-z0-9._-]+$' -or
            $manifest.Files.Count -ne $payload.Count) { throw 'Invalid package manifest' }
        $checked = @{}
        foreach ($file in $manifest.Files) {
            $name = $file.Name
            if ($name -isnot [string] -or $name -cnotin $payload -or $checked.ContainsKey($name) -or
                !$seen.ContainsKey($name) -or $seen[$name] -ne $file.Size -or
                $file.SHA256 -isnot [string] -or $file.SHA256 -notmatch '^[a-f0-9]{64}$' -or
                (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $stage $name)).Hash -ne $file.SHA256) {
                throw 'Invalid package payload'
            }
            $checked[$name] = $true
        }
        $setup = Join-Path $stage 'InstallWindowsGuest.ps1'
        if ((Get-Command -Name $setup).Parameters.ContainsKey('PreserveServiceArguments')) {
            & $setup -PreserveServiceArguments
        } else {
            # Native274 supports only the original switches. Reject settings
            # that the earlier installer cannot represent without loss.
            $core = (Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestTool'").PathName
            $network = (Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestNetwork'").PathName
            $prefix = '"' + (Join-Path $installed 'nanabox-guest-tool.exe') + '" --service'
            $exchange = ' --exchange-root "' + (Join-Path $env:ProgramData 'NanaBox Guest Exchange') + '"'
            $options = @{}
            $expected = $prefix
            if ($core.Contains($exchange)) { $expected += $exchange; $options.EnableFileExchange = $true }
            if ($core.Contains(' --allow-clock-set')) { $expected += ' --allow-clock-set'; $options.AllowClockSet = $true }
            if ($core.Contains(' --allow-unicode-input')) { $expected += ' --allow-unicode-input'; $options.EnableUnicodeInput = $true }
            $expectedNetwork = $prefix + ' --network'
            if ($network.Contains(' --dns-tunnel')) { $expectedNetwork += ' --dns-tunnel'; $options.EnableDnsTunnel = $true }
            if ($core -ne $expected -or $network -ne $expectedNetwork) { throw 'Unsupported legacy service arguments' }
            & $setup @options
        }
    }
    $result = 'Success'
} catch {
    [IO.File]::WriteAllText((Join-Path $PSScriptRoot 'error.txt'),$_.Exception.Message)
} finally {
    $temporary = Join-Path $PSScriptRoot 'result.tmp'
    [IO.File]::WriteAllText($temporary,$result)
    [IO.File]::Move($temporary,(Join-Path $PSScriptRoot 'result.txt'))
    Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}
)NBPS";
        script.close();

        std::wstring command = L"\"" + shell.wstring() +
            L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File .\\maintain.ps1";
        if (uninstall) command += L" -Uninstall";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(shell.c_str(), command.data(), nullptr, nullptr, FALSE,
            DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, directory.c_str(), &startup, &child))
            throw std::system_error(GetLastError(), std::system_category(), "Cannot launch guest maintenance");
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    catch (...)
    {
        std::ofstream(directory / L"result.txt", std::ios::binary) << "Failed";
        throw;
    }
}
