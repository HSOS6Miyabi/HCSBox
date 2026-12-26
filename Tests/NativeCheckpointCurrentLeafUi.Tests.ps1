[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'

$repository = Split-Path -Parent $PSScriptRoot
$viewPath = Join-Path $repository 'NanaBox\NativeCheckpointManagerView.h'
$confirmationPath = Join-Path $repository 'NanaBox\CheckpointConfirmation.cpp'
$view = (Get-Content -LiteralPath $viewPath -Raw) -replace '\r?\n', ' '
$confirmation = (Get-Content -LiteralPath $confirmationPath -Raw) -replace '\r?\n', ' '
$candidate = (Get-Content -LiteralPath (Join-Path $repository 'NanaBox\CheckpointManagerTreeCandidate.h') -Raw) -replace '\r?\n', ' '
$tree = (Get-Content -LiteralPath (Join-Path $repository 'NanaBox\CheckpointTree.h') -Raw) -replace '\r?\n', ' '
$checks = 0
$failures = 0

function Assert-Contract([bool]$condition, [string]$name) {
    $script:checks++
    if ($condition) { return }
    $script:failures++
    Write-Error "FAIL: $name" -ErrorAction Continue
}

# The action must be exposed, and its eligibility must come from the catalog's
# CurrentParentId rather than from whatever tree node the user last selected.
Assert-Contract ($view -match '\{L"DeleteCurrentLeaf"\s*,\s*Chinese\?L"删除当前叶并整理":L"Delete current leaf and consolidate"\}') `
    'Delete current leaf is a visible manager action'
Assert-Contract ($view -match 'bool selected=action=="DeleteCurrentLeaf"\s*\?\s*!CurrentLeaf\.empty\(\)\s*:\s*!Selected\.empty\(\);') `
    'current-leaf action enablement uses CurrentLeaf, not the tree selection'
Assert-Contract ($view -match 'auto staged=StageCheckpointManagerTree\(value\);.*?CurrentLeaf=std::move\(staged\.CurrentLeaf\);') `
    'CurrentLeaf is projected only from the staged validated catalog'
Assert-Contract ($candidate -match 'BuildCheckpointTree\(ParseCheckpointTreeEntries\(rows\),catalog\.value\("CurrentParentId",std::string\(\)\)\).*?auto const& current=staged\.Layout\.CurrentParentId;\s*auto children=staged\.Layout\.Children\.find\(current\);\s*if\(!current\.empty\(\)&&\(children==staged\.Layout\.Children\.end\(\)\|\|children->second\.empty\(\)\)\)\s*staged\.CurrentLeaf=current;') `
    'CurrentLeaf candidate requires a current parent with no children'
Assert-Contract ($tree -match 'if\s*\(!Result\.CurrentParentId\.empty\(\)\s*&&\s*!Result\.Entries\.count\(Result\.CurrentParentId\)\)\s*throw std::invalid_argument\("The current checkpoint parent is missing"\);') `
    'staged tree rejects a missing nonempty current parent'
Assert-Contract ($view -match 'else if\(action=="DeleteCurrentLeaf"\)request\["Id"\]=state->CurrentLeaf;') `
    'request targets the catalog current leaf even when another node is selected'
Assert-Contract ($view -match 'if\(!state\|\|state->Closed\|\|state->Busy\|\|!state->RunButton\.IsEnabled\(\)\)co_return;') `
    'disabled actions cannot submit through Execute'

# Exercise the documented catalog eligibility cases. The source-contract checks
# above bind this fixture to the production wiring without loading XAML or a VM.
function Test-CurrentLeaf([string]$current, [string[]]$ids, [hashtable]$children) {
    if ([string]::IsNullOrEmpty($current) -or $current -notin $ids) { return '' }
    if ($children.ContainsKey($current) -and $children[$current].Count -gt 0) { return '' }
    return $current
}
$ids = @('A','B','C','D')
$edges = @{ A=@('B','D'); B=@('C') }
Assert-Contract ((Test-CurrentLeaf 'C' $ids $edges) -ceq 'C') 'current leaf with no children is eligible'
Assert-Contract ((Test-CurrentLeaf 'B' $ids $edges) -ceq '') 'current node with descendants is disabled'
Assert-Contract ((Test-CurrentLeaf '' $ids $edges) -ceq '') 'empty current parent is disabled'
Assert-Contract ((Test-CurrentLeaf 'missing' $ids $edges) -ceq '') 'missing current parent is disabled'

# Current-leaf deletion stays on the destructive confirmation path. Cancel
# leaves Approved false, while only the approve button sets it true.
Assert-Contract ($view -match 'bool destructive=action=="Restore"\|\|action=="Delete"\|\|action=="DeleteSubtree"\|\|action=="DeleteCurrentLeaf"\|\|action=="Recover";') `
    'current-leaf deletion requires destructive confirmation'
Assert-Contract ($view -match 'if\(state->Closed\|\|!approved\).*?co_return;') `
    'confirmation cancel returns before dispatch'
Assert-Contract ($confirmation -match 'bool Approved = false;.*?Cancel\.Click.*?Flyout\.Hide\(\);.*?ApproveClick.*?Current->Approved = true;') `
    'confirmation defaults to cancel and approves only on the approve button'

Write-Output "Current-leaf UI source/fixture checks: $checks checks, $failures failures"
if ($failures) { exit 1 }
