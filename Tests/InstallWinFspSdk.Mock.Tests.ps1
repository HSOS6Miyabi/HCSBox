[CmdletBinding()]
param([string]$ReportPath)

$ErrorActionPreference = 'Stop'
$script:InstallerScript = Join-Path $PSScriptRoot 'InstallWinFspSdk.ps1'
$script:ExpectedHash = '36ce01f9eedbbe6842b7fb4bedc79d7d4f71983e8aceb6877b46a07b331c7e19'
$script:ValidationParent = if ($ReportPath) { Split-Path -Parent ([IO.Path]::GetFullPath($ReportPath)) } else { [IO.Path]::GetTempPath() }
$script:ValidationRoot = Join-Path $script:ValidationParent ('WinFsp-Retry-Mock-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $script:ValidationParent -Force | Out-Null
New-Item -ItemType Directory -Path $script:ValidationRoot -Force | Out-Null

function Assert([bool]$condition, [string]$message) {
    if (-not $condition) { throw "Assertion failed: $message" }
}

function Invoke-WebRequest {
    [CmdletBinding()]
    param([uri]$Uri, [string]$OutFile, [int]$TimeoutSec)
    $script:Uris.Add($Uri.AbsoluteUri)
    $attempt = $script:Uris.Count - 1
    if ($script:SawPartialOnRetry -and $attempt -gt 0 -and (Test-Path -LiteralPath $OutFile)) {
        throw 'A partial file from the prior failed attempt was not removed.'
    }
    $outcome = $script:Outcomes[$attempt]
    if ($outcome -eq 'no-response') { throw [Exception]::new('Synthetic transport failure without a response object') }
    if ($outcome -like '618*' -or $outcome -eq '404') {
        Set-Content -LiteralPath $OutFile -Value 'partial download' -NoNewline
        if ($outcome -like '618*') { $script:SawPartialOnRetry = $true }
        $errorObject = [Exception]::new("Synthetic HTTP $outcome")
        if ($outcome -eq '404') {
            $errorObject | Add-Member -NotePropertyName Response -NotePropertyValue ([pscustomobject]@{StatusCode=404})
        } elseif ($outcome -like '618*') {
            $errorObject | Add-Member -NotePropertyName Response -NotePropertyValue ([pscustomobject]@{StatusCode=618})
        }
        throw $errorObject
    }
    Set-Content -LiteralPath $OutFile -Value 'synthetic installer bytes' -NoNewline
}

function Get-FileHash {
    [CmdletBinding()]
    param([string]$LiteralPath, [string]$Algorithm)
    if (-not (Test-Path -LiteralPath $LiteralPath -PathType Leaf)) { throw 'Hash requested for missing installer file.' }
    return [pscustomobject]@{Hash=$script:HashResult;Path=$LiteralPath;Algorithm=$Algorithm}
}

function Start-Process {
    [CmdletBinding()]
    param([string]$FilePath, [string[]]$ArgumentList, [switch]$Wait, [switch]$PassThru)
    $script:InstallCount++
    $script:InstallArgs = @($FilePath) + $ArgumentList
    return [pscustomobject]@{ExitCode=0}
}

function Start-Sleep {
    [CmdletBinding()]
    param([int]$Seconds)
    $script:SleepCalls.Add($Seconds)
}

function Reset-Scenario([string[]]$outcomes, [string]$hash = $script:ExpectedHash) {
    $script:Outcomes = $outcomes
    $script:Uris = [Collections.Generic.List[string]]::new()
    $script:SleepCalls = [Collections.Generic.List[int]]::new()
    $script:InstallCount = 0
    $script:InstallArgs = @()
    $script:HashResult = $hash
    $script:SawPartialOnRetry = $false
}

function Run-Scenario([string]$name, [string[]]$outcomes, [bool]$expectFailure, [int]$expectedCalls, [int]$expectedInstall, [string]$hash = $script:ExpectedHash) {
    Reset-Scenario $outcomes $hash
    $scenarioTemp = Join-Path $script:ValidationRoot $name
    New-Item -ItemType Directory -Path $scenarioTemp -Force | Out-Null
    $priorTemp = $env:TEMP; $priorTmp = $env:TMP
    $env:TEMP = $scenarioTemp; $env:TMP = $scenarioTemp
    $caught = $false
    $errorText = ''
    try { . $script:InstallerScript }
    catch { $caught = $true; $errorText = $_.Exception.Message }
    finally { $env:TEMP = $priorTemp; $env:TMP = $priorTmp }

    Assert ($caught -eq $expectFailure) "$name failure expectation (caught=$caught, error=$errorText)"
    Assert ($script:Uris.Count -eq $expectedCalls) "$name request count expected $expectedCalls, got $($script:Uris.Count)"
    Assert ($script:InstallCount -eq $expectedInstall) "$name install count expected $expectedInstall, got $($script:InstallCount)"
    Assert (@(Get-ChildItem -LiteralPath $scenarioTemp -Force).Count -eq 0) "$name temporary installer file was not cleaned up"
    foreach ($uri in $script:Uris) {
        $parsed = [uri]$uri
        Assert ($parsed.Host -eq 'github.com' -and $parsed.AbsolutePath -eq '/winfsp/winfsp/releases/download/v2.2/winfsp-2.2.26323.msi') "$name used an unexpected endpoint: $uri"
        Assert ($parsed.Query -match '^\?cacheBust=[0-9a-f]{32}$') "$name request omitted a fresh cacheBust nonce: $uri"
    }
    if ($expectedCalls -gt 1) {
        $nonces = @($script:Uris | ForEach-Object { ([uri]$_).Query })
        Assert (@($nonces | Select-Object -Unique).Count -eq $expectedCalls) "$name reused a redirect nonce"
    }
    if ($name -eq '618-retry-then-success') {
        Assert ($script:SawPartialOnRetry) '618 success case did not test cleanup of a partial failed download'
        Assert (($script:SleepCalls -join ',') -eq '1') 'retry sleep backoff did not use first-attempt delay'
        Assert ($script:InstallArgs[0] -eq 'msiexec.exe') 'success path did not dispatch the mocked installer'
    }
    if ($name -eq '618-exhausted') {
        Assert (($script:SleepCalls -join ',') -eq '1,2') 'exhausted retries used unexpected backoff delays'
    }
    Write-Output "PASS $name ($expectedCalls request(s), $expectedInstall install call(s))"
    return [pscustomobject]@{Name=$name;Requests=$script:Uris.ToArray();Installs=$script:InstallCount;Error=$errorText}
}

$results = @()
try {
    $results += Run-Scenario '618-retry-then-success' @('618','success') $false 2 1
    $results += Run-Scenario '618-exhausted' @('618','618','618') $true 3 0
    $results += Run-Scenario '404-terminal' @('404','success') $true 1 0
    $results += Run-Scenario 'missing-response-terminal' @('no-response','success') $true 1 0
    $results += Run-Scenario 'bad-sha-no-install' @('success') $true 1 0 'bad-hash'
    if ($ReportPath) {
        $fullReport = [IO.Path]::GetFullPath($ReportPath)
        $results | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $fullReport -Encoding utf8
        Write-Output "Mock report: $fullReport"
    }
    Write-Output 'All mocked WinFsp SDK download retry checks passed; no network or installer was used.'
} finally {
    Remove-Item -LiteralPath $script:ValidationRoot -Recurse -Force
}
