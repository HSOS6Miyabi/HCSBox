[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$WinFspSdkDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$serverOutput = Join-Path $OutputDirectory 'guest-filesystem'
& (Join-Path $repository 'GuestTool\BuildGuestFilesystemServer.ps1') -OutputDirectory $serverOutput
if ($LASTEXITCODE -ne 0) { throw "Guest filesystem server build failed: $LASTEXITCODE" }
$server = Join-Path $serverOutput 'nanabox-guest-files.exe'

$nativeOutput = Join-Path $OutputDirectory 'native-callbacks'
& (Join-Path $PSScriptRoot 'BuildWinFspPlan9CallbackTest.ps1') `
    -OutputDirectory $nativeOutput `
    -Source (Join-Path $PSScriptRoot 'WinFspPlan9NativeAppendCallbacks.Tests.cpp') `
    -ExecutableName 'WinFspPlan9NativeAppendCallbacks.Tests.exe' `
    -WinFspSdkDirectory $WinFspSdkDirectory
if ($LASTEXITCODE -ne 0) { throw "Native append callback build failed: $LASTEXITCODE" }

$fixtureRoot = Join-Path $env:TEMP ('NanaBox-NativeAppend-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixtureRoot | Out-Null
[IO.File]::WriteAllText((Join-Path $fixtureRoot 'append'), 'base')
[IO.File]::WriteAllText((Join-Path $fixtureRoot 'source'), 'source')
[IO.File]::WriteAllText((Join-Path $fixtureRoot 'target'), 'target')
[IO.File]::WriteAllText((Join-Path $fixtureRoot 'parallel'), '')

$probe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$probe.Start()
$port = ([Net.IPEndPoint]$probe.LocalEndpoint).Port
$probe.Stop()
$stdout = Join-Path $OutputDirectory 'guest-server.stdout.log'
$stderr = Join-Path $OutputDirectory 'guest-server.stderr.log'
$arguments = "-root `"$fixtureRoot`" -allow-write -test-tcp 127.0.0.1:$port"
$process = Start-Process -FilePath $server -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
try {
    $ready = $false
    for ($attempt = 0; $attempt -lt 100; $attempt++) {
        if ($process.HasExited) { throw "Guest filesystem test server exited: $(Get-Content -LiteralPath $stderr -Raw)" }
        $client = [Net.Sockets.TcpClient]::new()
        try { $client.Connect('127.0.0.1', $port); $ready = $true; break }
        catch { Start-Sleep -Milliseconds 100 }
        finally { $client.Dispose() }
    }
    if (-not $ready) { throw 'Guest filesystem test server did not accept loopback connections.' }
    $executable = Join-Path $nativeOutput 'WinFspPlan9NativeAppendCallbacks.Tests.exe'
    python (Join-Path $PSScriptRoot 'WinFspPlan9CallbackEnvironment.py') $executable $port
    if ($LASTEXITCODE -ne 0) { throw "Native append callback test failed: $LASTEXITCODE" }
} finally {
    if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force }
}
