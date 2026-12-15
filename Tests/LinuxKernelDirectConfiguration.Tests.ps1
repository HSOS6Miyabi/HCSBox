#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$OutputDirectory = $env:TEMP,
    [switch]$RequireStandardUser
)
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Executable).Path
$root = Join-Path $OutputDirectory ('HCSBox-DirectBootConfig-' + [guid]::NewGuid().ToString('N'))
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
$isAdministrator = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if ($RequireStandardUser -and $isAdministrator) { throw 'Run from a standard-user token to verify the no-UAC path.' }
$null = New-Item -ItemType Directory -Path $root
# Apply only to this new fixture directory. Executor TEMP may inherit writable
# ACEs from other accounts; the native parser correctly refuses such inputs.
$acl = [Security.AccessControl.DirectorySecurity]::new()
$acl.SetAccessRuleProtection($true,$false)
foreach ($sid in @($identity.User.Value,'S-1-5-18','S-1-5-32-544') | Select-Object -Unique) {
    $rule = [Security.AccessControl.FileSystemAccessRule]::new(
        [Security.Principal.SecurityIdentifier]::new($sid),'FullControl',
        'ContainerInherit,ObjectInherit','None','Allow')
    $acl.AddAccessRule($rule)
}
Set-Acl -LiteralPath $root -AclObject $acl

function Test-Case([string]$Name, [hashtable]$Extra, [bool]$ExpectedSuccess, [bool]$ExpectTypedMode = $false) {
    $inputPath = Join-Path $root ($Name + '.7b')
    $outputPath = Join-Path $root ($Name + '.json')
    $config = @{
        Type='VirtualMachine'; Version=9; HcsIdentity=$null; Name='DirectBootFixture';
        GuestType='Linux'; SecureBoot=$false; ProcessorCount=1; MemorySize=512;
        Gpu=@{AssignmentMode='Disabled'}
    }
    foreach ($key in $Extra.Keys) { $config[$key] = $Extra[$key] }
    $text = @{NanaBox=$config} | ConvertTo-Json -Depth 12
    [IO.File]::WriteAllText($inputPath, $text, [Text.UTF8Encoding]::new($true))
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    $start.RedirectStandardError = $true
    foreach ($argument in @('--check-config',$inputPath,$outputPath)) {
        $start.ArgumentList.Add($argument)
    }
    $before = (Get-FileHash -LiteralPath $inputPath).Hash
    $process = [Diagnostics.Process]::Start($start)
    $errorOutput = $process.StandardError.ReadToEndAsync()
    try {
        if (!$process.WaitForExit(20000)) {
            $process.Kill()
            throw "Configuration check timed out: $Name"
        }
        $exitCode = $process.ExitCode
        $ok = $exitCode -eq 0
        $stderr = $errorOutput.GetAwaiter().GetResult()
    } finally { $process.Dispose() }
    if (!(Test-Path -LiteralPath $outputPath -PathType Leaf)) {
        throw "Configuration check did not write a report ($Name, exit ${exitCode}): $stderr"
    }
    $report = Get-Content -LiteralPath $outputPath -Raw | ConvertFrom-Json
    if ($ok -ne $ExpectedSuccess -or $report.Success -ne $ExpectedSuccess) {
        throw "Unexpected configuration check result ($Name): $($report | ConvertTo-Json -Compress)"
    }
    if ($ExpectedSuccess -and (!$report.RoundTripStable -or $report.HostAdmissionChecked -ne $false -or
        (($report.TypedBootMode -eq 'LinuxKernelDirect') -ne $ExpectTypedMode))) {
        throw "Invalid read-only boot configuration receipt: $Name"
    }
    if ((Get-FileHash -LiteralPath $inputPath).Hash -cne $before) {
        throw "Configuration check changed the input: $Name"
    }
}

# Deliberately nonexistent paths: --check-config must not attempt to open them.
$boot = @{KernelFilePath='C:/fixture-does-not-exist/vmlinux';InitRdPath='C:/fixture-does-not-exist/initrd';KernelCmdLine='console=ttyS0'}
Test-Case 'valid-v9' @{LinuxKernelDirect=$boot} $true $true
Test-Case 'reject-v8' @{Version=8;LinuxKernelDirect=$boot} $false
Test-Case 'reject-windows' @{GuestType='Windows';LinuxKernelDirect=$boot} $false
Test-Case 'reject-secure-boot' @{SecureBoot=$true;LinuxKernelDirect=$boot} $false
Test-Case 'reject-uefi-console' @{ComPorts=@{UefiConsole='ComPort1'};LinuxKernelDirect=$boot} $false
Test-Case 'reject-expert-override' @{LinuxKernelDirect=$boot;AdditionalHcsSettings=@{chipset=@{uefi=@{}}}} $false
Test-Case 'reject-unc' @{LinuxKernelDirect=@{KernelFilePath='\\not-a-host\share\vmlinux'}} $false
Test-Case 'legacy-uefi' @{Version=8} $true
Write-Host "Typed Linux Direct Boot configuration checks passed: $root"
