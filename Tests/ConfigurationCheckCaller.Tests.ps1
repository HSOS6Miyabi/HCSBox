[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$ScratchParent = [IO.Path]::GetTempPath(),
    [switch]$RequireStandardUser
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Run this test with PowerShell 7.' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = ([Security.Principal.WindowsPrincipal]::new($identity)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if ($RequireStandardUser -and $admin) { throw 'Use a normal, non-elevated PowerShell for this test.' }
$exe = (Get-Item -LiteralPath $Executable).FullName
$root = Join-Path ([IO.Path]::GetFullPath($ScratchParent)) ('HCSBox-ConfigTest-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
try {
    # Pin the fixture to the real effective caller, SYSTEM and Administrators.
    # A CI sandbox may have additional inherited write grants on children.
    $acl = Get-Acl -LiteralPath $root
    $acl.SetAccessRuleProtection($true, $false)
    $sids = @($identity.User, [Security.Principal.SecurityIdentifier]::new('S-1-5-18'),
        [Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
    foreach ($sid in $sids) {
        $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
            $sid, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow'))
    }
    Set-Acl -LiteralPath $root -AclObject $acl

    function Invoke-Check([string]$Source,[string]$Report) {
        $info = [Diagnostics.ProcessStartInfo]::new($exe)
        $info.UseShellExecute = $false
        $info.WorkingDirectory = $root
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        foreach ($argument in @('--check-config', $Source, $Report)) {
            $info.ArgumentList.Add($argument)
        }
        $process = [Diagnostics.Process]::Start($info)
        try {
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            if (!$process.WaitForExit(20000)) {
                $process.Kill()
                throw 'The read-only configuration check timed out.'
            }
            [pscustomobject]@{ ExitCode=$process.ExitCode; Stderr=$stderr.GetAwaiter().GetResult();
                Stdout=$stdout.GetAwaiter().GetResult() }
        } finally { $process.Dispose() }
    }

    $source = Join-Path $root 'test configuration.7b'
    $report = Join-Path $root 'result with spaces.json'
    [IO.File]::WriteAllText($source,
        '{"NanaBox":{"Type":"VirtualMachine","Version":1,"GuestType":"Windows","Name":"NoBootFixture","ProcessorCount":1,"MemorySize":512}}',
        [Text.UTF8Encoding]::new($true))
    $before = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $status = Invoke-Check $source $report
    if ($status.ExitCode -ne 0) { throw ('Config check failed: code ' + $status.ExitCode + ' stderr: ' + $status.Stderr) }
    $receipt = Get-Content -LiteralPath $report -Raw | ConvertFrom-Json
    if (!$receipt.Success -or !$receipt.RoundTripStable -or $receipt.HostAdmissionChecked -or
        $receipt.StorageContentChecked -or $receipt.ConfigurationModified -or
        $receipt.ScsiDeviceCount -ne 0 -or $receipt.NetworkAdapterCount -ne 0) {
        throw 'No valid read-only configuration receipt.'
    }
    if ($receipt.ConfiguredStorage.Scope -cne 'TypedConfigurationOnly' -or
        $receipt.ConfiguredStorage.NativePropertiesQueried -cne $false -or
        $receipt.ConfiguredStorage.Controllers.Count -ne 1 -or
        $receipt.ConfiguredStorage.Controllers[0].Slots.Count -ne 0 -or
        $null -ne $receipt.ConfiguredStorage.RequestedVmWideQos.IopsMaximum) {
        throw 'The native storage configuration summary is missing or misstates the scope.'
    }
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $before) { throw 'Input was changed.' }
    $receiptHash = (Get-FileHash -LiteralPath $report -Algorithm SHA256).Hash
    if ((Invoke-Check $source $report).ExitCode -eq 0 -or
        (Get-FileHash -LiteralPath $report -Algorithm SHA256).Hash -ne $receiptHash) {
        throw 'An existing report was overwritten.'
    }
    $bad = Join-Path $root 'invalid.7b'
    $badReport = Join-Path $root 'invalid.json'
    [IO.File]::WriteAllText($bad, '{', [Text.UTF8Encoding]::new($false))
    $badStatus = Invoke-Check $bad $badReport
    if ($badStatus.ExitCode -eq 0) { throw 'Invalid configuration was accepted.' }
    $badReceipt = Get-Content -LiteralPath $badReport -Raw | ConvertFrom-Json
    if ($badReceipt.Success -or $badReceipt.Stage -cne 'parse-and-roundtrip-configuration') {
        throw 'The failure did not identify the configuration stage.'
    }
    # Check documented boundaries through the same read-only CLI. These fixtures
    # contain a synthetic VM configuration only, no disks or network adapters.
    # Trailing JSON whitespace contributes to the actual byte limit without
    # changing the typed configuration.
    function Assert-BoundaryResult([string]$Source,[string]$Report,[bool]$ExpectedSuccess,[string]$Case) {
        $sourceHash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash
        $result = Invoke-Check $Source $Report
        if (!(Test-Path -LiteralPath $Report -PathType Leaf)) {
            throw ($Case + ': expected a new structured report.')
        }
        $parsed = Get-Content -LiteralPath $Report -Raw | ConvertFrom-Json
        if ($ExpectedSuccess) {
            if ($result.ExitCode -ne 0 -or !$parsed.Success -or !$parsed.RoundTripStable -or
                $parsed.HostAdmissionChecked -or $parsed.StorageContentChecked -or
                $parsed.ConfigurationModified -or $parsed.ScsiDeviceCount -ne 0 -or
                $parsed.NetworkAdapterCount -ne 0) {
                throw ($Case + ': expected successful typed-only validation.')
            }
        } elseif ($result.ExitCode -eq 0 -or $parsed.Success -or
            $parsed.Stage -cne 'parse-and-roundtrip-configuration') {
            throw ($Case + ': expected rejection at the configuration parsing stage.')
        }
        if ((Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash -ne $sourceHash) {
            throw ($Case + ': input was changed.')
        }
    }
    $utf8 = [Text.UTF8Encoding]::new($false)
    $json = [IO.File]::ReadAllText($source)
    $bytes = 16 * 1024 * 1024
    $jsonBytes = $utf8.GetByteCount($json)
    foreach ($length in @($bytes, ($bytes + 1))) {
        $sized = Join-Path $root ("size-" + $length + ".7b")
        $sizedReport = Join-Path $root ("size-" + $length + ".json")
        [IO.File]::WriteAllText($sized, ($json + (' ' * ($length - $jsonBytes))), $utf8)
        if ((Get-Item -LiteralPath $sized).Length -ne $length) {
            throw 'The byte-boundary fixture has the wrong size.'
        }
        Assert-BoundaryResult $sized $sizedReport ($length -eq $bytes) ("size " + $length)
    }

    # nlohmann::json invokes the callback at depth zero for the outer object.
    # A root-level unknown member with N arrays and one integer leaf produces
    # the leaf event at depth N+1. The command permits depth 64, rejects >64.
    # The typed parser intentionally ignores this unknown outer member.
    foreach ($arrayCount in @(63,64)) {
        $nested = Join-Path $root ("depth-" + ($arrayCount + 1) + ".7b")
        $nestedReport = Join-Path $root ("depth-" + ($arrayCount + 1) + ".json")
        $nestedText = $json.Substring(0, $json.Length - 1) +
            ',"DepthFixture":' + ('[' * $arrayCount) + '0' + (']' * $arrayCount) + '}'
        [IO.File]::WriteAllText($nested, $nestedText, $utf8)
        Assert-BoundaryResult $nested $nestedReport ($arrayCount -eq 63) ("depth " + ($arrayCount + 1))
    }

    # Use a .json input so the coincident source/report check is tested
    # independently of the required report suffix.
    $same = Join-Path $root 'same.json'
    [IO.File]::WriteAllText($same, $json, $utf8)
    $sameHash = (Get-FileHash -LiteralPath $same -Algorithm SHA256).Hash
    $sameStatus = Invoke-Check $same $same
    if ($sameStatus.ExitCode -eq 0 -or
        (Get-FileHash -LiteralPath $same -Algorithm SHA256).Hash -ne $sameHash) {
        throw 'Coincident source/report was accepted or modified.'
    }
    $sameError = $sameStatus.Stderr | ConvertFrom-Json
    if ($sameError.Success -or $sameError.Stage -cne 'validate-local-paths') {
        throw 'Coincident source/report did not identify path validation.'
    }

    $wrongSuffix = Join-Path $root 'wrong-suffix.txt'
    $wrongStatus = Invoke-Check $source $wrongSuffix
    if ($wrongStatus.ExitCode -eq 0 -or (Test-Path -LiteralPath $wrongSuffix) -or
        (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $before) {
        throw 'A report with the wrong suffix was accepted, created, or changed the input.'
    }
    $wrongError = $wrongStatus.Stderr | ConvertFrom-Json
    if ($wrongError.Success -or $wrongError.Stage -cne 'validate-local-paths') {
        throw 'Wrong report suffix did not identify path validation.'
    }

    Write-Output ("Caller-owned configuration check passed (administrative token: " + $admin + ").")
} finally {
    # Only clean the fresh GUID-named fixture beneath the caller-selected scratch parent.
    $expectedRoot = [IO.Path]::GetFullPath($root)
    $expectedParent = [IO.Path]::GetFullPath($ScratchParent).TrimEnd([IO.Path]::DirectorySeparatorChar)
    $item = Get-Item -LiteralPath $expectedRoot -Force
    if ($item.FullName -ine $expectedRoot -or
        $item.Parent.FullName.TrimEnd([IO.Path]::DirectorySeparatorChar) -ine $expectedParent -or
        $item.Name -notmatch '^HCSBox-ConfigTest-[0-9a-f]{32}$' -or
        ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw 'Refusing cleanup of a non-fixture or reparse directory.'
    }
    Remove-Item -LiteralPath $expectedRoot -Recurse -Force
}
