#Requires -Version 7.0
param([Parameter(Mandatory)][string]$Executable, [string]$OutputDirectory=$env:TEMP)
# Uses the production no-start CLI. No UAC, real disk, ISO or HCS VM.
$ErrorActionPreference='Stop'
$exe = (Resolve-Path -LiteralPath $Executable).Path
$root = Join-Path $OutputDirectory ('HCSBox-UefiBootCheck-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $root
$id = '59359ea4-c529-43d8-864f-b8cc05bef6a6'
$other = '6a7515b3-df11-40c4-aae6-eb2dcb15a52b'
$boot = @{ControllerId=$id;Location=0;StopOnBootFailure=$false}

function Test-Case([string]$Name, [hashtable]$Extra, [bool]$Accept, [bool]$Typed=$false) {
    $config = @{Type='VirtualMachine';Version=9;HcsIdentity=$null;Name='UefiScsiBootFixture';GuestType='Linux'
        ProcessorCount=1;MemorySize=512;SecureBoot=$false;Gpu=@{AssignmentMode='Disabled'}
        ScsiControllers=@(@{Id=$other;Name='Other'},@{Id=$id;Name='Boot'})
        ScsiDevices=@(@{ControllerId=$id;Location=0;Type='VirtualDisk';Path='C:/fixture-not-present/boot.vhdx'})
    }
    foreach ($key in $Extra.Keys) { $config[$key] = $Extra[$key] }
    $in = Join-Path $root ($Name + '.7b')
    $out = Join-Path $root ($Name + '.json')
    $source = @{NanaBox=$config} | ConvertTo-Json -Depth 12
    [IO.File]::WriteAllText($in,$source,[Text.UTF8Encoding]::new($true))
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute=$false
    foreach ($argument in @('--check-config',$in,$out)) { $start.ArgumentList.Add($argument) }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if (!$child.WaitForExit(20000)) { $child.Kill(); throw "Timed out: $Name" }
        $success = $child.ExitCode -eq 0
    } finally { $child.Dispose() }
    $report = Get-Content -LiteralPath $out -Raw | ConvertFrom-Json
    if ($success -ne $Accept -or $report.Success -ne $Accept) { throw "Wrong result for $Name" }
    if ($Accept -and (!$report.RoundTripStable -or $report.HostAdmissionChecked -ne $false -or
        (($report.TypedBootMode -eq 'UefiScsiBoot') -ne $Typed))) { throw "Untrustworthy receipt for $Name" }
    if ($Typed -and ($report.UefiScsiBoot.ControllerId -ne $id -or $report.UefiScsiBoot.Location -ne 0 -or
        $report.UefiScsiBoot.StopOnBootFailure -ne $false)) { throw "Wrong boot readback for $Name" }
    if ([IO.File]::ReadAllText($in) -cne $source) { throw "Input modified: $Name" }
}

Test-Case 'exact-disk-slot' @{UefiScsiBoot=$boot} $true $true
Test-Case 'mounted-iso' @{UefiScsiBoot=$boot;ScsiDevices=@(@{ControllerId=$id;Location=0;Type='VirtualImage';Path='C:/fixture-not-present/boot.iso'})} $true $true
Test-Case 'legacy-uefi' @{Version=8} $true
Test-Case 'reject-legacy-version' @{Version=8;UefiScsiBoot=$boot} $false
Test-Case 'reject-empty-dvd' @{UefiScsiBoot=$boot;ScsiDevices=@(@{ControllerId=$id;Location=0;Type='VirtualImage'})} $false
Test-Case 'reject-physical' @{UefiScsiBoot=$boot;ScsiDevices=@(@{ControllerId=$id;Location=0;Type='PhysicalDevice';Path='\\.\PhysicalDrive99'})} $false
Test-Case 'reject-implicit-lun' @{UefiScsiBoot=$boot;ScsiDevices=@(@{ControllerId=$id;Type='VirtualDisk';Path='boot.vhdx'})} $false
Test-Case 'reject-missing-controller' @{UefiScsiBoot=@{ControllerId='446c327d-fcb8-4705-8fad-72008a20f8ab';Location=0}} $false
Test-Case 'reject-missing-slot' @{UefiScsiBoot=@{ControllerId=$other;Location=0}} $false
Test-Case 'reject-nonzero-lun' @{UefiScsiBoot=@{ControllerId=$id;Location=1}} $false
Test-Case 'reject-expert' @{UefiScsiBoot=$boot;AdditionalHcsSettings=@{chipset=@{uefi=@{BootThis=@{}}}}} $false
Test-Case 'reject-direct-boot' @{UefiScsiBoot=$boot;LinuxKernelDirect=@{KernelFilePath='C:/boot/vmlinux'}} $false
Write-Host "UEFI SCSI configuration checks passed: $root"
