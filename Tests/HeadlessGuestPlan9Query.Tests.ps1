[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$headlessPath = Join-Path $repository 'NanaBox\HeadlessGuestQuery.h'
$networkPath = Join-Path $repository 'NanaBox\MirroredNetworking.cpp'
$guestPath = Join-Path $repository 'GuestTool\WddmGuest.cpp'
$mountsPath = Join-Path $repository 'GuestTool\WindowsPlan9Mounts.h'
$cliPath = Join-Path $repository 'NanaBox\NanaBox.cpp'
$headless = [IO.File]::ReadAllText($headlessPath)
$network = [IO.File]::ReadAllText($networkPath)
$guest = [IO.File]::ReadAllText($guestPath)
$mounts = [IO.File]::ReadAllText($mountsPath)
$cli = [IO.File]::ReadAllText($cliPath)
$checks = 0
$failures = 0

function Check([bool]$condition, [string]$label) {
    $script:checks++
    if (-not $condition) {
        $script:failures++
        Write-Output "FAIL: $label"
    }
}

function Region([string]$text, [string]$pattern, [string]$label) {
    $match = [regex]::Match($text, $pattern)
    Check $match.Success $label
    if ($match.Success) { return $match.Value }
    return ''
}

$queryBody = Region $headless '(?s)inline nlohmann::json Query\(Paths &paths,.*?(?=\n\} // namespace HeadlessGuestQuery)' 'headless query implementation is present'
if ($queryBody) {
    Check ($queryBody.Contains('resource == "plan9" ? "Plan9Shares"')) 'plan9 maps to the fixed Plan9Shares resource'
    Check ($queryBody.Contains('QueryGuestTools(winrt::guid(epoch), resource == "plan9" ? "Plan9Shares"')) 'Plan9Shares uses the authenticated guest-tools query entry point'
    Check (-not ($queryBody -match 'Plan9Mount|Plan9Unmount|RequestType.{0,20}(Mount|Unmount)')) 'headless Plan9 path does not select a mount or unmount action'
    Check ($queryBody.Contains('if (!::EqualSid(ownerSid.data(), paths.CurrentSid()) && !(system && protectedConfiguration))')) 'runtime owner and protected-system configuration gate remains'
    Check ($queryBody.Contains('RuntimeControlOwner owner{pid, RuntimeControlDetail::CreationTime(process.get())}')) 'owner process creation identity remains pinned'
    Check ($queryBody.Contains('RequireRuntimeHcsIdentity(configuration,status)')) 'initial HCS identity check remains'
    Check ($queryBody.Contains('auto epoch = runtime()')) 'query captures the initial runtime epoch'
    Check ($queryBody.Contains('if (epoch != CanonicalNativeCheckpointId(instance.at("RuntimeId").get<std::string>()))')) 'initial HCS epoch must match the runtime-control instance'
    Check ($queryBody.Contains('if (runtime() != epoch || Read(configurationFile) != text ||')) 'post-query runtime epoch and exact configuration check remain'
    Check ($queryBody.Contains('{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", instance}')) 'post-query status is bound to the original expected instance'
    Check ($queryBody.Contains('RuntimeControlDetail::RequireInstance(instance, RuntimeInstanceFromStatus(after))')) 'post-query owner epoch is revalidated'
}

$runner = Region $headless '(?s)inline int RunHeadlessGuestQuery\(.*?(?=\n\} // namespace NanaBox)' 'headless CLI runner is present'
if ($runner) {
    $reportValidation = $runner.IndexOf('paths.ValidateFile(report.get())', [StringComparison]::Ordinal)
    $resourceGate = $runner.IndexOf('resource != "lifecycle"', [StringComparison]::Ordinal)
    $dispatch = $runner.IndexOf('HeadlessGuestQuery::Query(', [StringComparison]::Ordinal)
    Check ($reportValidation -ge 0 -and $resourceGate -gt $reportValidation -and $dispatch -gt $resourceGate) 'report ACL validation precedes resource dispatch and query'
    Check ($runner.Contains('resource!="plan9"')) 'plan9 is accepted only by the existing bounded resource allowlist'
}
Check ($cli.Contains('<lifecycle|system|heartbeat|shutdown|plan9>')) 'CLI usage advertises plan9 resource'

$guestTool = Region $network '(?s)std::string NanaBox::RunGuestToolsAction\(.*?(?=\nvoid NanaBox::TypeGuestUnicodeText)' 'guest-tools dispatcher is present'
if ($guestTool) {
    $plan9Branch = Region $guestTool '(?s)if \(Action == "Plan9Shares".*?// Diagnostics remain on the network service' 'Plan9Shares dispatcher branch is present'
    if ($plan9Branch) {
        Check ($plan9Branch.Contains(': "Query"')) 'Plan9Shares selects Query as its default operation'
        Check ($plan9Branch.Contains('{"RequestType", Verb}')) 'the selected Plan9 operation is sent as RequestType'
        Check ($plan9Branch.Contains('}, Stop, 30, Plan9ServiceId)')) 'Plan9 query is sent only to the fixed Plan9 service endpoint'
        Check ($plan9Branch.Contains('return Json{{"Success", true}, {"ResourceType", Action}, {"Data", Reply}}.dump(2);')) 'Plan9 branch returns before generic core/GNS routing'
        Check ($plan9Branch.Contains('Action == "Plan9Mount" ? "Mount"') -and $plan9Branch.Contains(': "Query"')) 'Plan9Shares uses Query while distinct mount CLI actions retain separate verbs'
    }
}

$queryHandler = Region $guest '(?s)if \(request\.at\("RequestType"\) == "Query"\) response = manager\.Query\(\);.*?else throw std::runtime_error\("Unsupported GPU mount operation"\);' 'guest Plan9 request handler is present'
if ($queryHandler) {
    $readOnlyQuery = $queryHandler.IndexOf('response = manager.Query()', [StringComparison]::Ordinal)
    $mutator = $queryHandler.IndexOf('manager.Plan9Action(', [StringComparison]::Ordinal)
    Check ($readOnlyQuery -ge 0 -and $mutator -gt $readOnlyQuery) 'guest Query dispatch is distinct from Mount/Unmount dispatch'
    Check $queryHandler.Contains('response = manager.Query()') 'guest Query dispatch calls the read-only manager query'
}

$managerQuery = Region $guest '(?s)Json Query\(\)\s*\{.*?(?=\n\s*Json Plan9Action)' 'guest manager query is present'
if ($managerQuery) {
    Check ($managerQuery.Contains('result.update(UserPlan9.Query())')) 'guest query reports Plan9 mount state'
    Check (-not ($managerQuery -match 'UserPlan9\.(Action|Update)|\.Unmount\(|\.Mount\(')) 'guest manager Query does not invoke Plan9 mutation handlers'
}

$plan9Query = Region $mounts '(?s)Json Query\(\)\s*\{.*?(?=\n\s*void Update\()' 'Plan9 state query implementation is present'
if ($plan9Query) {
    Check ($plan9Query.Contains('row["Mounted"]=ready')) 'Plan9 query reports existing mount readiness'
    Check (-not ($plan9Query -match '\b(Start|Unmount|Mount|Save|Action)\s*\(')) 'Plan9 state query has no mount, unmount, start, save, or action call'
}

Write-Output "HeadlessGuestPlan9Query source-contract checks=$checks failures=$failures."
if ($failures) { exit 1 }
