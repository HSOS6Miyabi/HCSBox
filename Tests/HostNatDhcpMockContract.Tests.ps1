#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$mockPath = Join-Path $repoRoot 'NanaBox\SettingsHostMock.h'
$operationsPath = Join-Path $repoRoot 'NanaBox\VirtualMachineSettingsPage.h'
$viewPath = Join-Path $repoRoot 'NanaBox\HostNatDhcpView.h'
$mock = [IO.File]::ReadAllText($mockPath)
$operations = [IO.File]::ReadAllText($operationsPath)
$view = [IO.File]::ReadAllText($viewPath)
$checks = 0
$failures = [System.Collections.Generic.List[string]]::new()

function Check([bool]$condition, [string]$name) {
    $script:checks++
    if (-not $condition) { $script:failures.Add($name) }
}

$listStart = $mock.IndexOf('if(Action=="HostNatDhcpList")')
$unsupportedStart = $mock.IndexOf('if(Action.starts_with("HostNatDhcp"))', $listStart)
$nextHandler = $mock.IndexOf('if(Action.starts_with("HcsNamespace"))', $unsupportedStart)
if ($listStart -lt 0 -or $unsupportedStart -lt 0 -or $nextHandler -lt 0) {
    throw 'SettingsHostMock NAT/DHCP routing block is missing or moved outside the Manage dispatcher.'
}
$listRoute = $mock.Substring($listStart, $unsupportedStart - $listStart)
$unsupportedRoute = $mock.Substring($unsupportedStart, $nextHandler - $unsupportedStart)

Check ($operations.Contains('std::function<winrt::hstring(winrt::hstring const&, winrt::hstring const&)> Manage')) `
    'host management mock callback returns a WinRT string'
Check ($listRoute.Contains('return winrt::to_hstring(Json{{"Success",true},{"Synthetic",true},')) `
    'HostNatDhcpList returns serialized JSON through the declared callback type'
Check ($listRoute.Contains('{"Items",Json::array()}') -and $listRoute.Contains('{"NativeCallMade",false}') -and $listRoute.Contains('{"Applied",false}')) `
    'list response has an empty array and explicitly reports no native call or application'
Check (($listStart -lt $unsupportedStart) -and $listRoute.Contains('"Success",true')) `
    'inventory route is handled before the fail-closed unsupported action route'
Check ($unsupportedRoute.Contains('throw winrt::hresult_not_implemented(')) `
    'other NAT/DHCP mock actions fail explicitly as unsupported'

$initializeStart = $view.IndexOf('void Initialize()')
$applyStart = $view.IndexOf('void ApplyRunResult(')
$runStart = $view.IndexOf('winrt::fire_and_forget Run(winrt::hstring action')
$runEnd = $view.IndexOf('void Action(', $runStart)
if ($initializeStart -lt 0 -or $applyStart -lt 0 -or $runStart -lt $applyStart -or $runEnd -lt 0) {
    throw 'HostNatDhcpView initialization/run flow could not be located.'
}
$initializeFlow = $view.Substring($initializeStart, $view.Length - $initializeStart)
$runFlow = $view.Substring($applyStart, $runEnd - $applyStart)
$runBody = $view.Substring($runStart, $runEnd - $runStart)
Check ($initializeFlow.Contains('Run(L"HostNatDhcpList")')) 'view startup requests the inventory action'
Check ($runBody.Contains('manage(action,winrt::to_hstring(arguments.dump()))')) `
    'view passes the JSON request through the mock-compatible string callback'
Check ($runFlow.Contains('data.List.at("Items"); if (!items.is_array())')) `
    'view consumes Items as a JSON array'
Check ($runFlow.Contains('Records.size()')) 'empty inventory is a valid zero-network state'
Check ($runBody.Contains('auto owner = weak_from_this();') -and
    $runBody.Contains('dispatcher.RunAsync(') -and
    $runBody.Contains('if (auto view = owner.lock()) view->CompleteRun(action, data);')) `
    'background result dispatch uses a weak owner and skips a destroyed view'
Check (-not $runBody.Contains('apartment_context') -and
    -not $runBody.Contains('resume_foreground')) `
    'background operation returns to UI only through the dispatcher callback'

if ($failures.Count) {
    Write-Output ("SettingsHostMock DHCP contract: {0} checks, {1} failed" -f $checks, $failures.Count)
    $failures | ForEach-Object { Write-Output ("FAIL: " + $_) }
    exit 1
}
Write-Output ("SettingsHostMock DHCP contract: {0} checks passed" -f $checks)
