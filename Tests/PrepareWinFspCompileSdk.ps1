#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$Installer,
    [string]$ScratchParent = [IO.Path]::GetTempPath(),
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'Use the Python extractor directly on other platforms.' }
$parent = Get-Item -LiteralPath $ScratchParent -Force
if (-not $parent.PSIsContainer) { throw 'WinFsp SDK scratch parent must be a directory.' }
for ($item = $parent; $null -ne $item; $item = $item.Parent) {
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'WinFsp SDK scratch cannot have linked or redirected ancestors.'
    }
}
$root = Join-Path $parent.FullName ('HCSBox-WinFspSdk-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $root) { throw 'WinFsp SDK scratch path already exists.' }

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
try { $sid = $identity.User } finally { $identity.Dispose() }
if ($null -eq $sid) { throw 'Could not establish ownership of WinFsp SDK scratch.' }
$acl = [Security.AccessControl.DirectorySecurity]::new()
$acl.SetOwner($sid)
$acl.SetAccessRuleProtection($true, $false)
foreach ($trust in @($sid, [Security.Principal.SecurityIdentifier]::new('S-1-5-18'),
                       [Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))) {
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
        $trust, 'FullControl', 'ContainerInherit, ObjectInherit', 'None', 'Allow'))
}
# Atomic creation with a protected DACL, even if the runner's temp parent has
# writable inherited entries. Never change that parent's permissions.
[void][IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($root), $acl)
$pythonPath = (Get-Command $Python -CommandType Application | Select-Object -First 1).Source
$sdk = Join-Path $root 'sdk'
$download = $null
try {
    if (-not $Installer) {
        $download = Join-Path $root 'winfsp-2.2.26323.msi'
        $Installer = $download
        $uri = 'https://github.com/winfsp/winfsp/releases/download/v2.2/winfsp-2.2.26323.msi'
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            try {
                # Never reuse a time-limited release-asset redirect.
                $request = $uri + '?cacheBust=' + [guid]::NewGuid().ToString('N')
                Invoke-WebRequest -Uri $request -OutFile $Installer -TimeoutSec 120 -ErrorAction Stop
                break
            } catch {
                $response = $_.Exception.Response
                if (-not $response -or [int]$response.StatusCode -ne 618 -or $attempt -eq 3) { throw }
                if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download -Force }
                Start-Sleep -Seconds $attempt
            }
        }
    }
    $result = & $pythonPath -B (Join-Path $PSScriptRoot 'ExtractWinFspSdk.py') --installer $Installer --output-directory $sdk
    if ($LASTEXITCODE -ne 0 -or $result -cne $sdk) { throw 'Pinned WinFsp SDK extraction failed.' }
    Write-Output $sdk
} finally {
    if ($download -and (Test-Path -LiteralPath $download)) {
        Remove-Item -LiteralPath $download -Force
    }
}
