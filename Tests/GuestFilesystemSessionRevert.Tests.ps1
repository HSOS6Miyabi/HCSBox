[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$sourcePath = Join-Path $repository 'GuestTool\GuestFilesystemSessionAgent.cpp'
$source = [IO.File]::ReadAllText($sourcePath)
$checks = 0
$failures = 0

function Check([bool]$condition, [string]$label) {
    $script:checks++
    if (-not $condition) {
        $script:failures++
        Write-Output "FAIL: $label"
    }
}

$caller = [regex]::Match($source, '(?s)void Caller\(\)\s*\{(?<body>.*?)\n\s*\}\s*struct Entry')
Check $caller.Success 'production Caller body is present'
if ($caller.Success) {
    $body = $caller.Groups['body'].Value
    $impersonate = $body.IndexOf('::CoImpersonateClient()', [StringComparison]::Ordinal)
    $authCheck = [regex]::Match($body, 'if\s*\(\s*FAILED\(status\)\s*\)\s*throw')
    $revert = [regex]::Match($body, 'struct\s+Revert\s*\{\s*~Revert\(\)\s+noexcept\s*\{\s*if\s*\(\s*FAILED\s*\(\s*::CoRevertToSelf\(\)\s*\)\s*\)\s*\{\s*::TerminateProcess\s*\(\s*::GetCurrentProcess\(\)\s*,\s*ERROR_CANNOT_IMPERSONATE\s*\)\s*;\s*::ExitProcess\s*\(\s*ERROR_CANNOT_IMPERSONATE\s*\)\s*;\s*\}\s*\}\s*\}\s*revert\s*;')

    Check ($impersonate -ge 0 -and $authCheck.Success -and $impersonate -lt $body.IndexOf($authCheck.Value, [StringComparison]::Ordinal) -and $body.IndexOf($authCheck.Value, [StringComparison]::Ordinal) -lt $revert.Index) 'revert guard is installed only after successful client impersonation'
    Check $revert.Success 'CoRevertToSelf failure is checked in a noexcept scope guard'
    Check ([regex]::Matches($body, '::CoRevertToSelf\s*\(').Count -eq 1) 'Caller has no unchecked second CoRevertToSelf call'
    if ($revert.Success) {
        $kill = $revert.Value.IndexOf('::TerminateProcess', [StringComparison]::Ordinal)
        $fallback = $revert.Value.IndexOf('::ExitProcess', [StringComparison]::Ordinal)
        Check ($kill -ge 0 -and $fallback -gt $kill) 'revert failure terminates the process and has an ExitProcess fallback'
        Check ([regex]::Matches($revert.Value, 'ERROR_CANNOT_IMPERSONATE').Count -eq 2) 'both termination paths use ERROR_CANNOT_IMPERSONATE'
    }
}

$invoke = [regex]::Match($source, '(?s)HRESULT STDMETHODCALLTYPE Invoke\(.*?(?=\n\s*class Factory)')
Check $invoke.Success 'production COM Invoke body is present'
if ($invoke.Success) {
    $invokeBody = $invoke.Value
    $callerCall = $invokeBody.IndexOf('Caller()', [StringComparison]::Ordinal)
    $ordinaryCheck = $invokeBody.IndexOf('Session::OrdinaryDesktop()', [StringComparison]::Ordinal)
    $dispatch = $invokeBody.IndexOf('Value->Command(request)', [StringComparison]::Ordinal)
    Check ($callerCall -ge 0 -and $ordinaryCheck -gt $callerCall -and $dispatch -gt $ordinaryCheck) 'COM invokes Caller and the no-thread-token guard before command dispatch'
}

Write-Output "GuestFilesystemSessionRevert source-contract checks=$checks failures=$failures."
if ($failures) { exit 1 }
