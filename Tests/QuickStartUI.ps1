param(
    [Parameter(Mandatory=$true)][string]$Executable,
    [string]$OutputDirectory = (Join-Path $env:TEMP ('NanaBox-Workspace-' + [guid]::NewGuid())),
    [switch]$SkipOwnedCapture,
    [string]$CrashDumpTool
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'ModalUI.ps1')
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$Executable = (Resolve-Path $Executable).Path
$testId = [guid]::NewGuid().ToString('N')
$key = "HKCU:\Software\NanaBox\WorkspaceHistoryTests\$testId"
New-Item -Path $key -Force | Out-Null
$first = Join-Path $OutputDirectory 'Windows development.7b'
$second = Join-Path $OutputDirectory 'Linux workspace.7b'
$missing = Join-Path $OutputDirectory 'Unavailable machine.7b'
$report = Join-Path $OutputDirectory 'started.txt'
if (Test-Path -LiteralPath $report) { Remove-Item -LiteralPath $report -Force }
foreach ($entry in @(@($first,'Windows development','Windows'),@($second,'Linux workspace','Linux'))) {
    $configuration = @{NanaBox=@{Type='VirtualMachine';Version=1;Name=$entry[1];GuestType=$entry[2];ProcessorCount=4;MemorySize=4096;Gpu=@{AssignmentMode='Disabled'}}} | ConvertTo-Json -Depth 10
    [IO.File]::WriteAllText($entry[0],$configuration,(New-Object Text.UTF8Encoding($true)))
}
New-ItemProperty -Path $key -Name Paths -PropertyType MultiString -Value @($first,$second,$missing) -Force | Out-Null
$folder = Join-Path $OutputDirectory 'Team workspace'
$nested = Join-Path $folder 'Nested'
$emptyFolder = Join-Path $OutputDirectory 'Empty workspace'
$unavailableFolder = Join-Path $OutputDirectory 'Disconnected workspace'
New-Item -ItemType Directory -Path $nested,$emptyFolder -Force | Out-Null
$folderMachine = Join-Path $nested 'Nested Linux.7B'
Copy-Item -LiteralPath $second -Destination $folderMachine
New-ItemProperty -Path $key -Name Folders -PropertyType MultiString -Value @($folder,$emptyFolder,$unavailableFolder) -Force | Out-Null

function Start-Welcome {
    Start-NanaBoxUITestProcess $Executable ('--test-quickstart "'+$testId+'" "'+$report+'"')
}
function Start-WelcomeCrashMonitor([int]$targetProcessId) {
    if (-not $CrashDumpTool) { return }
    $prefix = Join-Path $OutputDirectory "WelcomeCrash-$targetProcessId"
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = (Resolve-Path -LiteralPath $CrashDumpTool).Path
    $start.Arguments = '-accepteula -ma -e -n 1 ' + $targetProcessId + ' "' + $prefix + '.dmp"'
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $monitor = [Diagnostics.Process]::Start($start)
    [pscustomobject]@{
        Process = $monitor
        Output = $monitor.StandardOutput.ReadToEndAsync()
        Error = $monitor.StandardError.ReadToEndAsync()
        Prefix = $prefix
    }
}
function Stop-WelcomeCrashMonitor($monitor) {
    if (-not $monitor) { return }
    try {
        if (-not $monitor.Process.WaitForExit(30000)) {
            $monitor.Process.Kill()
            $monitor.Process.WaitForExit()
        }
        [IO.File]::WriteAllText(($monitor.Prefix + '.procdump.stdout.log'),$monitor.Output.GetAwaiter().GetResult())
        [IO.File]::WriteAllText(($monitor.Prefix + '.procdump.stderr.log'),$monitor.Error.GetAwaiter().GetResult())
    } finally {
        $monitor.Process.Dispose()
    }
}
$process = Start-Welcome
$crashMonitor = $null
$captureFailures = New-Object 'System.Collections.Generic.List[string]'
$root = [System.Windows.Automation.AutomationElement]::RootElement
$pidCondition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,[int]$process.Id)
$desc = [System.Windows.Automation.TreeScope]::Descendants
$children = [System.Windows.Automation.TreeScope]::Children
function Show-Control($element,[hashtable]$revealState) {
    $scrollItem = $null
    if (-not $revealState.ScrollItemAttempted) {
        $revealState.ScrollItemAttempted = $true
        if ($element.TryGetCurrentPattern([System.Windows.Automation.ScrollItemPattern]::Pattern,[ref]$scrollItem)) {
            $scrollItem.ScrollIntoView()
            return
        }
    }
    # Buttons in the quick-actions ScrollViewer need not expose ScrollItemPattern.
    # Offscreen bounds can be empty, so scan from the top once per lookup instead
    # of inferring a direction. Reacquire the target and verify visibility after
    # every step; never reset the scan on the next polling iteration.
    $ancestor = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($element)
    while ($null -ne $ancestor) {
        $scroll = $null
        if ($ancestor.TryGetCurrentPattern([System.Windows.Automation.ScrollPattern]::Pattern,[ref]$scroll) -and
            $scroll.Current.VerticallyScrollable) {
            if (-not $revealState.ScanStarted) {
                $scroll.SetScrollPercent(-1,0)
                $revealState.ScanStarted = $true
            } elseif ($scroll.Current.VerticalScrollPercent -lt 100) {
                $scroll.Scroll([System.Windows.Automation.ScrollAmount]::NoAmount,
                    [System.Windows.Automation.ScrollAmount]::SmallIncrement)
            }
            return
        }
        $ancestor = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($ancestor)
    }
}
function Find-Control([string]$Id,[switch]$Optional,[switch]$Reveal) {
    $until = [DateTime]::UtcNow.AddSeconds(30)
    $revealState = @{ScrollItemAttempted=$false;ScanStarted=$false}
    $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$Id)
    do {
        if ($process.HasExited) { throw "Quick start exited: $($process.ExitCode)" }
        foreach ($handle in [NanaBoxNativeDialogs]::Windows($process.Id,$false)) {
            if (-not [NanaBoxNativeDialogs]::IsWindowEnabled($handle)) { continue }
            try {
                $w = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
                $e = $w.FindFirst($desc,$condition)
                if ($null -ne $e -and -not $e.Current.IsOffscreen) { return $e }
                if ($null -ne $e -and $Reveal -and -not $Optional) { Show-Control $e $revealState }
            } catch [System.Windows.Automation.ElementNotAvailableException] {}
        }
        if ($Optional) { return $null }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $until)
    throw "UI control unavailable: $Id"
}
function Select-Scope([string]$Id) {
    $scope = Find-Control 'WorkspaceScopeBox'
    $expand = $scope.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $expand.Expand()
    $item = Find-Control $Id
    $item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    if ($expand.Current.ExpandCollapseState -eq [System.Windows.Automation.ExpandCollapseState]::Expanded) { $expand.Collapse() }
}
function Wait-WorkspaceList([string]$FirstName) {
    $deadline = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $item = Find-Control 'RecentWorkspace0' -Optional
        if ($FirstName) {
            if ($item -and $item.Current.Name -like "*$FirstName*") { return }
        } elseif (-not $item -and (Find-Control 'WorkspaceEmptyText' -Optional)) {
            $status = Find-Control 'WorkspaceStatusText' -Optional
            if ($status -and $status.Current.Name -and $status.Current.Name -notmatch '…|\.\.\.') { return }
        }
        Start-Sleep -Milliseconds 150
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Workspace scope did not finish loading: $FirstName"
}
function Select-Workspace([string]$Id) {
    $item = Find-Control $Id
    $item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    $deadline = [DateTime]::UtcNow.AddSeconds(8)
    $selected = $false
    $detail = ''
    do {
        $current = Find-Control $Id -Optional
        $detailControl = Find-Control 'WorkspaceSelectedDetail' -Optional
        if ($current -and $detailControl) {
            try {
                $selected = $current.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected
                $detail = $detailControl.Current.Name
                if ($selected -and $detail -and $current.Current.Name.IndexOf($detail,[StringComparison]::OrdinalIgnoreCase) -ge 0) { return }
            } catch [System.Windows.Automation.ElementNotAvailableException] {}
        }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Workspace selection did not commit: $Id; IsSelected=$selected; SelectedDetail=$detail"
}
function Search-Workspace([string]$Value) {
    $input = Find-Control 'WorkspaceSearchBox'
    $input.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue($Value)
    Start-Sleep -Milliseconds 250
}
function Assert-Workspace([string]$Id,[string]$Name) {
    $entry = Find-Control $Id
    if ($entry.Current.Name -notlike "*$Name*") { throw "Wrong workspace entry: $($entry.Current.Name)" }
}
function Capture-Welcome([string]$Name) {
    Start-Sleep -Milliseconds 350
    $windowHandle = [NanaBoxNativeDialogs]::MainWindow($process.Id)
    if ($windowHandle -eq [IntPtr]::Zero) { throw 'No visible native NanaBox window for capture' }
    Save-NanaBoxWindowScreenshot $Executable $windowHandle (Join-Path $OutputDirectory ($Name+'.png'))
}
function Invoke-Control([string]$Id) {
    Write-Host "Invoke: $Id"
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    do {
        $element = Find-Control $Id -Reveal
        if ($element.Current.IsEnabled) {
            $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
            return
        }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Control stayed disabled: $Id"
}
function Find-OwnedWindowContaining([string]$Id) {
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$Id)
    do {
        foreach ($handle in [NanaBoxNativeDialogs]::Windows($process.Id,$true)) {
            if (-not [NanaBoxNativeDialogs]::IsWindowEnabled($handle)) { continue }
            try {
                $window = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
                $element = $window.FindFirst($desc,$condition)
                if ($null -ne $element) { return $handle }
            } catch [System.Windows.Automation.ElementNotAvailableException] {}
        }
        Start-Sleep -Milliseconds 150
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Owned window not found: $Id"
}
function Wait-NativeWindowClosed([IntPtr]$handle,[string]$Id) {
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ([NanaBoxNativeDialogs]::IsWindow($handle)) {
        if ([DateTime]::UtcNow -ge $deadline) { throw "Dialog did not close: $Id ($handle)" }
        Start-Sleep -Milliseconds 100
    }
}
function Close-WindowContaining([string]$Id) {
    $handle = Find-OwnedWindowContaining $Id
    if (-not [NanaBoxNativeDialogs]::RequestClose($handle)) { throw "Cannot close owned window: $Id" }
    Wait-NativeWindowClosed $handle $Id
}
function Capture-OwnedWindow([string]$Control,[string]$Name,[IntPtr]$handle = [IntPtr]::Zero) {
    if ($SkipOwnedCapture) {
        Write-Host "Skipped owned-window capture: $Name. Review the same production page with DialogsUI disk-create/disk-resize fixtures."
        return
    }
    if ($handle -eq [IntPtr]::Zero) { $handle = Find-OwnedWindowContaining $Control }
    Start-Sleep -Milliseconds 350
    try {
        $imagePath = Join-Path $OutputDirectory ($Name+'.png')
        Save-NanaBoxWindowScreenshot $Executable $handle $imagePath
        Assert-NanaBoxDialogScreenshot $imagePath
    } catch {
        $captureFailures.Add($Name+': '+$_.Exception.Message)
        Write-Warning ("Screenshot failed; continuing independent functional checks: " + $_.Exception.Message)
    }
    if (-not [NanaBoxNativeDialogs]::IsWindow($handle)) {
        throw "Owned window closed during screenshot: $Name ($handle)"
    }
}
try {
    $crashMonitor = Start-WelcomeCrashMonitor $process.Id
    Assert-Workspace 'RecentWorkspace0' 'Windows development'
    Assert-Workspace 'RecentWorkspace1' 'Linux workspace'
    Assert-Workspace 'RecentWorkspace2' 'Unavailable machine'
    Capture-Welcome 'welcome-recent'
    if ($crashMonitor -and $crashMonitor.Process.HasExited) { throw 'Welcome crash monitor exited before disk and workspace actions.' }
    Select-Scope 'WorkspaceScopeFolder0'
    Wait-WorkspaceList 'Linux workspace'
    Select-Workspace 'RecentWorkspace0'
    if ((Find-Control 'WorkspaceRemoveButton').Current.IsEnabled) { throw 'Folder-discovered machines must not offer history removal' }
    Capture-Welcome 'welcome-folder-nested'
    Search-Workspace 'no matching folder machine'
    Wait-WorkspaceList ''
    Capture-Welcome 'welcome-folder-search-empty'
    Select-Scope 'WorkspaceScopeFolder1'
    Wait-WorkspaceList ''
    Capture-Welcome 'welcome-folder-empty'
    Select-Scope 'WorkspaceScopeFolder2'
    Wait-WorkspaceList ''
    Capture-Welcome 'welcome-folder-unavailable'
    Select-Scope 'WorkspaceScopeRecent'
    Wait-WorkspaceList 'Windows development'
    Invoke-ModalAction $process.Id 'WorkspaceAddFolderButton' { Invoke-NativeDialogButton $process.Id 2 }
    if (@((Get-ItemProperty -Path $key -Name Folders).Folders).Count -ne 3) { throw 'Canceling folder picker changed folder registration' }

    Select-Workspace 'RecentWorkspace2'
    if ((Find-Control 'WorkspaceStartButton').Current.IsEnabled) { throw 'Unavailable workspace must not be startable' }
    if ((Find-Control 'WorkspaceSettingsButton').Current.IsEnabled) { throw 'Unavailable workspace must not be editable' }
    Search-Workspace 'Linux workspace'
    Assert-Workspace 'RecentWorkspace0' 'Linux workspace'
    if (Find-Control 'RecentWorkspace1' -Optional) { throw 'Search did not filter the workspace list' }
    Search-Workspace 'no matching machine'
    $null = Find-Control 'WorkspaceEmptyText'
    Capture-Welcome 'welcome-search-empty'
    Search-Workspace ''
    Select-Workspace 'RecentWorkspace0'
    if (-not (Find-Control 'WorkspaceStartButton').Current.IsEnabled) { throw 'Valid workspace cannot be started' }
    $window = [System.Windows.Automation.AutomationElement]::FromHandle([NanaBoxNativeDialogs]::MainWindow($process.Id))
    $aboutEntry = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::AutomationIdProperty,'QuickStartAboutButton')
    if ($null -ne $window.FindFirst($desc,$aboutEntry)) { throw 'The welcome page exposed the removed About entry' }
    # UI Automation sizes are physical pixels; the test cases specify XAML DIPs.
    $dpiScale = [NanaBoxNativeDialogs]::GetDpiForWindow([NanaBoxNativeDialogs]::MainWindow($process.Id)) / 96.0
    if ($dpiScale -le 0) { throw 'Cannot query the test window DPI' }
    [NanaBoxNativeDialogs]::ResizeWithinWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id),[int](680 * $dpiScale),[int](520 * $dpiScale))
    Start-Sleep -Milliseconds 350
    $start = Find-Control 'WorkspaceStartButton'
    $remove = Find-Control 'WorkspaceRemoveButton'
    if ($start.Current.IsOffscreen -or $remove.Current.IsOffscreen) { throw 'Workspace actions clipped in a small window' }
    Capture-Welcome 'welcome-small-window'
    [NanaBoxNativeDialogs]::ResizeWithinWorkArea([NanaBoxNativeDialogs]::MainWindow($process.Id),[int](900 * $dpiScale),[int](660 * $dpiScale))
    Start-Sleep -Milliseconds 350
    $launchPickerOwner = [NanaBoxNativeDialogs]::MainWindow($process.Id)
    Invoke-ModalAction $process.Id 'QuickStartLaunchVirtualMachineButton' -Window $launchPickerOwner -VerifiedNativePicker
    Invoke-ModalAction $process.Id 'QuickStartVirtualMachineSettingsButton' { Invoke-NativeDialogButton $process.Id 2 }
    Invoke-Control 'QuickStartCreateVirtualMachineButton'
    Close-WindowContaining 'NameTextBox'
    Invoke-Control 'QuickStartCreateVirtualHardDiskButton'
    $diskWindow = Find-OwnedWindowContaining 'CreateButton'
    Capture-OwnedWindow 'CreateButton' 'disk-create' $diskWindow
    Invoke-ModalAction $process.Id 'FileNameBrowseButton' { Invoke-NativeDialogButton $process.Id 2 $diskWindow } -Window $diskWindow
    Invoke-Control 'CreateButton'
    Capture-OwnedWindow 'CreateButton' 'disk-create-invalid' $diskWindow
    $message = Find-Control 'DiskValidationMessage'
    if ([string]::IsNullOrWhiteSpace($message.Current.Name)) { throw 'Missing disk validation message' }
    Invoke-Control 'CancelButton'
    Wait-NativeWindowClosed $diskWindow 'CreateButton'
    Invoke-Control 'QuickStartResizeVirtualHardDiskButton'
    $diskWindow = Find-OwnedWindowContaining 'ResizeButton'
    Capture-OwnedWindow 'ResizeButton' 'disk-resize' $diskWindow
    Invoke-ModalAction $process.Id 'FileNameBrowseButton' { Invoke-NativeDialogButton $process.Id 2 $diskWindow } -Window $diskWindow
    Invoke-Control 'ResizeButton'
    Capture-OwnedWindow 'ResizeButton' 'disk-resize-invalid' $diskWindow
    $message = Find-Control 'DiskValidationMessage'
    if ([string]::IsNullOrWhiteSpace($message.Current.Name)) { throw 'Missing disk validation message' }
    Invoke-Control 'CancelButton'
    Wait-NativeWindowClosed $diskWindow 'ResizeButton'
    Invoke-ModalAction $process.Id 'QuickStartCompactVirtualHardDiskButton' { Invoke-NativeDialogButton $process.Id 2 }
    Select-Workspace 'RecentWorkspace0'
    Invoke-Control 'WorkspaceSettingsButton'
    Close-WindowContaining 'NameTextBox'
    Assert-Workspace 'RecentWorkspace0' 'Windows development'
    Select-Workspace 'RecentWorkspace0'
    Invoke-Control 'WorkspaceRemoveButton'
    Start-Sleep -Milliseconds 500
    Assert-Workspace 'RecentWorkspace0' 'Linux workspace'
    if (-not (Test-Path -LiteralPath $first)) { throw 'Removing a workspace deleted its configuration file' }
    if ((Get-ItemProperty -Path $key -Name Paths).Paths -contains $first) { throw 'Removed workspace remains in persistent history' }
    Select-Workspace 'RecentWorkspace0'
    $welcomeHandle = [NanaBoxNativeDialogs]::MainWindow($process.Id)
    if ($welcomeHandle -eq [IntPtr]::Zero) { throw 'Welcome window was unavailable before launch' }
    Invoke-Control 'WorkspaceStartButton'
    Start-Sleep -Milliseconds 500
    if ($process.HasExited) { throw "Starting a workspace exited the welcome process: $($process.ExitCode)" }
    $currentWelcomeHandle = [NanaBoxNativeDialogs]::MainWindow($process.Id)
    if ($currentWelcomeHandle -eq [IntPtr]::Zero -or $currentWelcomeHandle -ne $welcomeHandle) {
        throw 'Starting a workspace closed or replaced the welcome window'
    }
    Select-Workspace 'RecentWorkspace0'
    Assert-Workspace 'RecentWorkspace0' 'Linux workspace'
    $startAfterLaunch = Find-Control 'WorkspaceStartButton'
    if (-not $startAfterLaunch.Current.IsEnabled) { throw 'Welcome workspace selection was not usable after launch' }
    Capture-Welcome 'welcome-started-window-remains-open'
    if (Test-Path -LiteralPath $report) { throw 'Test launch report was written before the welcome window closed' }
    if (-not $process.CloseMainWindow()) { throw 'Could not close the welcome window after the launch callback' }
    if (-not $process.WaitForExit(15000)) { throw 'Welcome process did not exit after manual window close' }
    if (-not (Test-Path -LiteralPath $report) -or (Get-Content -LiteralPath $report -Raw) -ne $second) { throw 'Incorrect workspace selected for launch' }
    $previousMonitor = $crashMonitor
    $crashMonitor = $null
    Stop-WelcomeCrashMonitor $previousMonitor
    $process = Start-Welcome
    $crashMonitor = Start-WelcomeCrashMonitor $process.Id
    $pidCondition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,[int]$process.Id)
    Assert-Workspace 'RecentWorkspace0' 'Linux workspace'
    Assert-Workspace 'RecentWorkspace1' 'Unavailable machine'
    if ($crashMonitor -and $crashMonitor.Process.HasExited) { throw 'Welcome crash monitor exited before restarted workspace actions.' }
    Invoke-ModalAction $process.Id 'WorkspaceClearButton' { Invoke-NativeDialogButton $process.Id 6 }
    $null = Find-Control 'WorkspaceEmptyText'
    if (Find-Control 'RecentWorkspace0' -Optional) { throw 'Clearing history left a workspace in the list' }
    if (-not (Test-Path -LiteralPath $second)) { throw 'Clearing history removed a configuration file' }
    Capture-Welcome 'welcome-empty'
    if (@((Get-ItemProperty -Path $key -Name Folders).Folders).Count -ne 3) { throw 'Clearing history removed registered folders' }
    Select-Scope 'WorkspaceScopeFolder0'
    Wait-WorkspaceList 'Linux workspace'
    Capture-Welcome 'welcome-folder-after-restart'
    Invoke-Control 'WorkspaceRemoveFolderButton'
    Wait-WorkspaceList ''
    if ((Get-ItemProperty -Path $key -Name Folders).Folders -contains $folder) { throw 'Folder removal did not persist' }
    if (-not (Test-Path -LiteralPath $folderMachine)) { throw 'Removing workspace registration deleted a configuration file' }
    Capture-Welcome 'welcome-folder-removed'

    if ($captureFailures.Count) { throw ("Functional checks completed, but visual capture failed: " + ($captureFailures -join '; ')) }
    Write-Host 'Verified workspace history, filtering, unavailable files, launch, settings, safe removal and persistent history, and all quick-start actions.'
 } catch {
    $failure = $_
    if ($process.HasExited) {
        Write-Warning ('Welcome process {0} exited with code 0x{1:X8} during the failed action.' -f $process.Id, $process.ExitCode)
    } else {
        try { Capture-Welcome 'welcome-failure' } catch { Write-Warning $_ }
        foreach ($id in @('WorkspaceSelectedName','WorkspaceSelectedDetail','WorkspaceScopeBox','WorkspaceRemoveButton','WorkspaceStartButton')) {
            try {
                $element = Find-Control $id -Optional
                if ($element) { Write-Host ("Failure state {0}: Enabled={1}; Name={2}" -f $id,$element.Current.IsEnabled,$element.Current.Name) }
            } catch { Write-Warning $_ }
        }
    }
    throw $failure
} finally {
    if (-not $process.HasExited) {
        [void]$process.CloseMainWindow()
        if (-not $process.WaitForExit(5000)) { Stop-Process -Id $process.Id -Force }
    }
    try { Stop-WelcomeCrashMonitor $crashMonitor }
    catch { Write-Warning ("Unable to finish Welcome crash monitor: " + $_.Exception.Message) }
    finally { Remove-Item -LiteralPath $key -Recurse -Force -ErrorAction SilentlyContinue }
}
