[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [Parameter(Mandatory=$true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$ExpectedSha256,
    [ValidateSet('CheckpointManager','NatDhcp')][string]$Mode = 'CheckpointManager'
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Settings UI visual receipt requires PowerShell 7.' }
$Executable = (Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
$receiptPath = Join-Path $OutputDirectory 'run-receipt.json'
if (Test-Path -LiteralPath $receiptPath) {
    throw "Refusing to overwrite an existing receipt; preserve it and use a fresh output directory: $receiptPath"
}
$uiScript = Join-Path $PSScriptRoot 'SettingsUI.ps1'
$startedUtc = [DateTime]::UtcNow.ToString('o')
$exitCode = 1
$errorText = $null
$runnerPid = $PID
$runnerImage = (Get-Process -Id $PID).Path
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$runnerElevated = (New-Object Security.Principal.WindowsPrincipal($identity)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
$hashBefore = $null
$hashAfter = $null
try {
    if (-not $runnerElevated) { throw 'Elevated PowerShell token required by the approved launcher.' }
    $hashBefore = (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash
    if ($hashBefore -cne $ExpectedSha256) { throw "Native executable SHA256 mismatch before launch: $hashBefore" }
    if ($Mode -eq 'CheckpointManager') {
        & $uiScript -Executable $Executable -OutputDirectory $OutputDirectory -CheckpointManagerVisualOnly
    } else {
        & $uiScript -Executable $Executable -OutputDirectory $OutputDirectory -NatDhcpVisualOnly
    }
    $exitCode = 0
} catch {
    $errorText = $_.ToString()
    $exitCode = 1
} finally {
    try { $hashAfter = (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash } catch {}
    $proofPath = Join-Path $OutputDirectory 'mock-ui-launch-proof.json'
    $proof = $null
    if (Test-Path -LiteralPath $proofPath) {
        try { $proof = Get-Content -LiteralPath $proofPath -Raw | ConvertFrom-Json } catch {}
    }
    $appPid = if ($proof -and $proof.processId) { [int]$proof.processId } else { $null }
    $windowFiles = @(Get-ChildItem -LiteralPath $OutputDirectory -File -Filter '*.window.txt' -ErrorAction SilentlyContinue)
    $windowPids = @($windowFiles | ForEach-Object {
        $text = [IO.File]::ReadAllText($_.FullName)
        if ($text -match '\bPID=(\d+)\b') { [int]$Matches[1] } else { -1 }
    })
    $captureFiles = @(Get-ChildItem -LiteralPath $OutputDirectory -File -Filter '*.capture-process.txt' -ErrorAction SilentlyContinue)
    $capturePathMatches = @($captureFiles | ForEach-Object {
        [IO.File]::ReadAllText($_.FullName) -match ('(?im)^PID=\d+; Executable=' + [regex]::Escape($Executable) + '; Arguments=--test-capture-window ')
    })
    $imagePrefix = if ($Mode -eq 'CheckpointManager') { 'checkpoint-manager-*.png' } else { 'nat-dhcp-*.png' }
    $images = @(Get-ChildItem -LiteralPath $OutputDirectory -File -Filter $imagePrefix -ErrorAction SilentlyContinue | ForEach-Object Name)
    $manifestRows = 0
    $manifestPath = Join-Path $OutputDirectory 'visual-manifest.json'
    if (Test-Path -LiteralPath $manifestPath) {
        try { $manifestRows = @((Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json)).Count } catch {}
    }
    $receipt = [ordered]@{
        receiptType = 'original-runner-output'
        runStartedUtc = $startedUtc
        runFinishedUtc = [DateTime]::UtcNow.ToString('o')
        exitCode = $exitCode
        error = $errorText
        runnerPid = $runnerPid
        runnerImage = $runnerImage
        runnerElevated = $runnerElevated
        uiScript = $uiScript
        mode = $Mode
        executable = $Executable
        executableSha256Before = $hashBefore
        executableSha256After = $hashAfter
        expectedSha256 = $ExpectedSha256.ToUpperInvariant()
        outputDirectory = $OutputDirectory
        appPidFromJsonMockProof = $appPid
        mockLaunchProofJson = $proof
        mockLaunchProofJsonSha256 = if (Test-Path -LiteralPath $proofPath) { (Get-FileHash -LiteralPath $proofPath -Algorithm SHA256).Hash } else { $null }
        screenshotCount = $images.Count
        screenshotNames = $images
        visualManifestRows = $manifestRows
        windowEvidenceCount = $windowFiles.Count
        windowPids = $windowPids
        allWindowPidsMatchMockApp = ($null -ne $appPid -and $windowPids.Count -gt 0 -and @($windowPids | Where-Object { $_ -ne $appPid }).Count -eq 0)
        captureHelperEvidenceCount = $captureFiles.Count
        captureHelperPathMatchesNativeBinary = $capturePathMatches
        allCaptureHelpersUseNativeBinary = ($capturePathMatches.Count -gt 0 -and @($capturePathMatches | Where-Object { -not $_ }).Count -eq 0)
        originalReceiptOverwritten = $false
        correctionMustBeWrittenSeparately = $true
    }
    $json = ConvertTo-Json -InputObject $receipt -Depth 8
    $stream = [IO.File]::Open($receiptPath,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
    try {
        $bytes = [Text.UTF8Encoding]::new($false).GetBytes($json + [Environment]::NewLine)
        $stream.Write($bytes,0,$bytes.Length)
    } finally { $stream.Dispose() }
}
exit $exitCode
