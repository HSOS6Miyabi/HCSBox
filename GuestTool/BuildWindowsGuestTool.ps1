param(
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64',
    [string]$OutputDirectory = $PSScriptRoot,
    [string]$JsonIncludeDirectory,
    [switch]$RunTests,
    [switch]$RunPortableTests,
    [switch]$IncludeCheckpointProvider
)
$ErrorActionPreference = 'Stop'

# A completed Windows native tool can briefly keep our own working directory
# open. Never let that obscure the real compiler or manifest error.
function Remove-OwnedGuestBuildScratch([string]$Path) {
    for ($attempt = 1; $attempt -le 6; $attempt++) {
        try {
            $entry = Get-Item -LiteralPath $Path -Force -ErrorAction Stop
            if (!$entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                Write-Warning "Did not remove unexpected Guest Tool scratch entry: $Path"
                return
            }
            Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
            return
        } catch [System.Management.Automation.ItemNotFoundException] {
            return
        } catch {
            if ($attempt -eq 6) {
                Write-Warning "Could not remove the Guest Tool scratch directory; retained $Path. $($_.Exception.Message)"
                return
            }
            Start-Sleep -Milliseconds (100 * $attempt)
        }
    }
}
if (($RunTests -or $RunPortableTests) -and $Architecture -ne 'x64') { throw 'Cross-compiled ARM64 binaries must be tested on ARM64 Windows.' }
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC was not found.' }
if ($JsonIncludeDirectory) {
    # nlohmann-json is header-only. An explicitly supplied, pre-provisioned
    # dependency also supports offline builds and portable MSVC installations.
    $inc = [IO.Path]::GetFullPath($JsonIncludeDirectory)
} else {
    if (-not $env:VCPKG_INSTALLATION_ROOT) { throw 'Set VCPKG_INSTALLATION_ROOT or pass -JsonIncludeDirectory for a provisioned nlohmann-json include directory.' }
    $vcpkg = Join-Path $env:VCPKG_INSTALLATION_ROOT 'vcpkg.exe'
    $PSNativeCommandUseErrorActionPreference = $false
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        & $vcpkg install "nlohmann-json:$Architecture-windows"
        if ($LASTEXITCODE -eq 0) { break }
        if ($attempt -lt 3) {
            Write-Warning "JSON dependency installation failed (attempt $attempt of 3); retrying."
            Start-Sleep -Seconds (5 * $attempt)
        }
    }
    if ($LASTEXITCODE -ne 0) { throw 'Cannot install the JSON library. A provisioned header-only dependency can be selected with -JsonIncludeDirectory.' }
    $inc = Join-Path $env:VCPKG_INSTALLATION_ROOT "installed\$Architecture-windows\include"
}
if (-not (Test-Path -LiteralPath (Join-Path $inc 'nlohmann\json.hpp') -PathType Leaf)) {
    throw 'The selected JSON include directory must contain nlohmann\json.hpp.'
}
$vc = Join-Path $vs ('VC\Auxiliary\Build\' + $(if ($Architecture -eq 'x64') {'vcvars64.bat'} else {'vcvarsamd64_arm64.bat'}))
if (-not (Test-Path -LiteralPath $vc)) { throw "MSVC target compiler is missing: $Architecture" }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$temporary = Join-Path ([IO.Path]::GetTempPath()) ('NanaBoxBuild-' + [guid]::NewGuid().ToString('N'))
$nativeLocation = [IO.Directory]::GetCurrentDirectory()
New-Item -ItemType Directory -Path $temporary | Out-Null
$pushedLocation = $false
try {
    Push-Location -LiteralPath $temporary
    $pushedLocation = $true
    foreach ($item in @(@('GuestTool.cpp','nanabox-guest-tool.exe'),@('WddmGuest.cpp','nanabox-gpu.exe'))) {
        $source = Join-Path $PSScriptRoot $item[0]
        $target = Join-Path $OutputDirectory $item[1]
        $cmd = 'call "' + $vc + '" && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /I"' + $inc + '" "' + $source + '" /Fe:"' + $target + '"'
        cmd /c $cmd
        if ($LASTEXITCODE -ne 0) { throw "GuestTool compilation failed: $($item[0])" }
        if ($RunTests -or $RunPortableTests) {
            & $target --self-test
            if ($LASTEXITCODE -ne 0) { throw "GuestTool test failed: $($item[0])" }
            if ($RunTests -and $item[0] -eq 'WddmGuest.cpp') {
                & $target --bind-filter-self-test
                if ($LASTEXITCODE -ne 0) { throw 'Native Bind Filter integration test failed.' }
            }
        }
    }
    # Embed the exact built service binary and its legacy CLI uninstaller. The
    # GUI launcher does not load elevated code from sibling files or tools.zip.
    Copy-Item -LiteralPath (Join-Path $OutputDirectory 'nanabox-guest-tool.exe') -Destination 'setup-service.exe'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'UninstallWindowsGuest.ps1') -Destination 'setup-uninstall.ps1'
    @('101 RCDATA "setup-service.exe"', '102 RCDATA "setup-uninstall.ps1"') | Set-Content -LiteralPath 'setup.rc' -Encoding ascii
    $source = Join-Path $PSScriptRoot 'WindowsGuestToolSetup.cpp'
    $target = Join-Path $OutputDirectory 'HCSBoxGuestToolSetup.exe'
    $cmd = 'call "' + $vc + '" && rc /nologo /fo setup.res setup.rc && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT "' + $source +
        '" setup.res /Fe:"' + $target + '" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTUAC:"level=''requireAdministrator'' uiAccess=''false''" advapi32.lib ole32.lib oleaut32.lib shell32.lib taskschd.lib user32.lib uuid.lib'
    cmd /c $cmd
    if ($LASTEXITCODE -ne 0) { throw 'Windows Guest Tool graphical setup compilation failed.' }
    # Check the PE resource itself; a sidecar manifest is not on the DVD.
    $inspect = 'call "' + $vc + '" && mt.exe -nologo -inputresource:"' + $target + '";#1 -out:setup-manifest.xml'
    cmd /d /c $inspect
    if ($LASTEXITCODE -ne 0) { throw 'Windows Guest Tool setup has no readable embedded manifest.' }
    $xml = [xml](Get-Content -LiteralPath 'setup-manifest.xml' -Raw)
    $level = $xml.SelectSingleNode("//*[local-name()='requestedExecutionLevel']")
    if (!$level -or $level.level -cne 'requireAdministrator' -or $level.uiAccess -cne 'false') {
        throw 'The Guest Tool installer must request administrator consent without UIAccess.'
    }
} finally {
    try {
        if ($pushedLocation) { Pop-Location }
        # A native subprocess can leave the PowerShell process's OS cwd in
        # the old directory even after the PowerShell location is restored.
        [IO.Directory]::SetCurrentDirectory($nativeLocation)
    } catch {
        Write-Warning "Could not restore the original Guest Tool build location: $($_.Exception.Message)"
    }
    Remove-OwnedGuestBuildScratch $temporary
}
if ($IncludeCheckpointProvider) {
    & (Join-Path $PSScriptRoot 'BuildWindowsGuestCheckpointVss.ps1') -Architecture $Architecture -OutputDirectory $OutputDirectory
}
