[CmdletBinding()]
param(
    [string]$DraftDirectory,
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = if ([string]::IsNullOrWhiteSpace($DraftDirectory)) { Join-Path $repository 'NanaBox' } else { Join-Path $DraftDirectory 'NanaBox' }
$callbackPath = Join-Path $nativeInclude 'HcsProcessCallbacks.h'
$managerPath = Join-Path $nativeInclude 'HcsOwnedProcessManager.h'
foreach ($path in @($callbackPath, $managerPath)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Callback fixture input not found: $path" }
}

$callbackHeader = Get-Content -LiteralPath $callbackPath -Raw
$notifyMatch = [regex]::Match($callbackHeader, '(?s)static void CALLBACK Notify\(HCS_EVENT\* event,void\* context\)noexcept\s*\{(?<body>.*?)\r?\n        }')
if (-not $notifyMatch.Success) { throw 'Could not locate callback Notify implementation.' }
$notify = $notifyMatch.Groups['body'].Value
if ($notify -notmatch 'std::try_to_lock') { throw 'Callback registry access is not try-lock/nonblocking.' }
$notifyCode = [regex]::Replace($notify, '(?m)//.*$', '')
if ($notifyCode -match '\b(Wait|Sleep|join)\b|Hcs[A-Z]\w*\s*\(|Streams') { throw 'Callback appears to wait or call HCS/stream work.' }

$manager = Get-Content -LiteralPath $managerPath -Raw
$pollMatch = [regex]::Match($manager, '(?s)void Poll\(Session& session\)(?<body>.*?)\r?\n        }\r?\n        nlohmann::json Summary')
if (-not $pollMatch.Success) { throw 'Could not locate the draft Poll(Session&) body.' }
$poll = $pollMatch.Groups['body'].Value
if ($manager -notmatch 'GetProcAddress\(Module,"HcsSetProcessCallback"\)') { throw 'SetProcessCallback is not resolved as an optional export.' }
if ($manager -notmatch 'WaitExit=Import<decltype\(WaitExit\)>\("HcsWaitForProcessExit"\)') { throw 'WaitExit is not retained as the mandatory authoritative API.' }
if ($poll -notmatch 'Functions\.WaitExit\(session\.Handle,0,document\.put\(\)\)') { throw 'Poll does not perform a zero-timeout authoritative WaitExit.' }
if ($poll -match 'ExitHint\(') { throw 'Poll appears to treat the callback hint as a substitute for WaitExit.' }
if ($poll -notmatch 'if\(SUCCEEDED\(status\)\).*?session\.Streams\.ProcessExited\(\)') { throw 'Stream process-exit handling is not gated by successful WaitExit.' }
if ($manager -notmatch 'session\.Callback\.Remove\(\);session\.Streams\.Stop\(\);if\(session\.Handle\)\{Functions\.Close\(session\.Handle\)') { throw 'Release does not remove callback state before closing the process handle.' }
if ($manager -notmatch 'session\.Callback\.Attach\(session\.Handle,Functions\.SetCallback\)') { throw 'Registration is not attached to the exact created process handle.' }
if ($manager -notmatch '\{"ProcessExitHint",session\.Callback\.ExitHint\(\)\}') { throw 'Callback exit hint is not surfaced in the next owner summary.' }
if ($manager -notmatch '\{"ProcessServiceDisconnected",session\.Callback\.Disconnected\(\)\}') { throw 'Callback disconnect hint is not surfaced in the next owner summary.' }

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsProcessCallbacks-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'HcsProcessCallbacks.Tests.cpp'
$exe = Join-Path $OutputDirectory 'HcsProcessCallbacks.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsProcessCallbacks.Tests.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /DNANABOX_TEST "/I$nativeInclude" $source "/Fo$obj" "/Fe$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS process callback fixture build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS process callback fixture failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-hcs-process-callback-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /DNANABOX_TEST /I"$nativeInclude" "$source" /Fo"$obj" /Fe"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS process callback fixture failed: $LASTEXITCODE" }
}
Write-Output "HCS process callback fake-seam fixture and production Poll checks passed. Output: $OutputDirectory"
