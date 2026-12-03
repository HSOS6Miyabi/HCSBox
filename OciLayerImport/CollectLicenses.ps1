param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [string]$Go = 'go'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# Build tool only. Use the same executable/toolchain as the helper build.
$goCommand = Get-Command $Go -CommandType Application -ErrorAction Stop
$Go = $goCommand.Source
function Invoke-Go([string[]]$Arguments) {
    $result = & $Go @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Go license prerequisite failed: $($Arguments -join ' ')" }
    return ($result -join "`n")
}
function Write-Json($Path, $Value) {
    [IO.File]::WriteAllText($Path, (($Value | ConvertTo-Json -Depth 20) + "`n"), (New-Object Text.UTF8Encoding $false))
}
$output = [IO.Path]::GetFullPath($OutputDirectory)
if ([IO.Path]::GetFileName($output) -ne 'OciLayerImport.Licenses') {
    throw 'OutputDirectory must end in OciLayerImport.Licenses.'
}
$temporary = Join-Path ([IO.Path]::GetTempPath()) ('NanaBoxOciLicenses-' + [Guid]::NewGuid().ToString('N'))
$stage = Join-Path $temporary 'licenses'
New-Item -ItemType Directory -Path $stage -Force | Out-Null
$oldWork = $env:GOWORK
$oldFlags = $env:GOFLAGS
try {
    $env:GOWORK = 'off'
    $env:GOFLAGS = '-mod=readonly'
    # Isolate download bookkeeping; never permit license collection to update committed pins.
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'go.mod') -Destination (Join-Path $temporary 'go.mod')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'go.sum') -Destination (Join-Path $temporary 'go.sum')
    $modfile = Join-Path $temporary 'go.mod'
    # Resolve packages from the real helper sources under exactly the target build
    # environment (GOOS/GOARCH/CGO_ENABLED), but keep module bookkeeping isolated.
    # Do not request tests or the entire module graph: neither is shipped in this exe.
    Push-Location $PSScriptRoot
    try {
        $paths = Invoke-Go @('list', "-modfile=$modfile", '-mod=readonly', '-deps', '-f', '{{if .Module}}{{if not .Module.Main}}{{.Module.Path}}{{end}}{{end}}', '.')
        $modulePaths = @($paths.Split("`n") | Where-Object { $_ } | Sort-Object -Unique)
        if ($modulePaths.Count -eq 0) { throw 'No external modules resolved for OCI helper target.' }
        $json = Invoke-Go (@('list', "-modfile=$modfile", '-mod=readonly', '-m', '-json') + $modulePaths)
        # Go emits adjacent objects, with each outer closing brace at column zero.
        $modules = ConvertFrom-Json ('[' + ([regex]::Replace($json, '(?m)^}\r?\n(?=\{)', '},')) + ']')
        $null = Invoke-Go @('mod', 'verify', "-modfile=$modfile")
        $goroot = Invoke-Go @('env', 'GOROOT')
        $version = Invoke-Go @('env', 'GOVERSION')
        $targetOS = Invoke-Go @('env', 'GOOS')
        $targetArch = Invoke-Go @('env', 'GOARCH')
        $targetCgo = Invoke-Go @('env', 'CGO_ENABLED')
    } finally { Pop-Location }
    $pins = @{}
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $PSScriptRoot 'go.sum'))) {
        $parts = $line.Split(' ')
        if ($parts.Length -eq 3) { $pins[$parts[0] + ' ' + $parts[1]] = $parts[2] }
    }
    $inventory = @()
    foreach ($module in @($modules | Where-Object { -not ($_.PSObject.Properties['Main'] -and $_.Main) } | Sort-Object Path)) {
        $effective = $module
        if ($module.PSObject.Properties['Replace']) { $effective = $module.Replace }
        if (-not $effective.PSObject.Properties['Version'] -or -not $effective.Version) {
            throw "Unpinned/local module replacement: $($module.Path)"
        }
        $key = $effective.Path + ' ' + $effective.Version
        if (-not $pins.ContainsKey($key) -or $pins[$key] -ne $effective.Sum) {
            throw "Module archive checksum is absent from committed go.sum: $key"
        }
        $destination = 'modules/' + $effective.Path + '@' + $effective.Version
        $licenseFiles = @(Get-ChildItem -LiteralPath $effective.Dir -File -Recurse | Where-Object {
            $_.Name -match '^(LICENSE|LICENCE|NOTICE|COPYING|COPYRIGHT|AUTHORS|PATENTS)([.\-_].*)?$'
        } | Sort-Object FullName)
        if ($licenseFiles.Count -eq 0) { throw "No license material found for $key" }
        $records = @()
        foreach ($file in $licenseFiles) {
            $relative = $file.FullName.Substring($effective.Dir.Length).TrimStart('\', '/').Replace('\', '/')
            $target = Join-Path $stage ($destination + '/' + $relative)
            New-Item -ItemType Directory -Path ([IO.Path]::GetDirectoryName($target)) -Force | Out-Null
            Copy-Item -LiteralPath $file.FullName -Destination $target
            $records += [ordered]@{ path = $destination + '/' + $relative; sha256 = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() }
        }
        $inventory += [ordered]@{ module = $module.Path; version = $module.Version; source = $effective.Path; sourceVersion = $effective.Version; sum = $effective.Sum; files = $records }
    }
    $toolchain = @()
    foreach ($name in @('LICENSE', 'PATENTS')) {
        $source = Join-Path $goroot $name
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Go toolchain license missing: $name" }
        New-Item -ItemType Directory -Path (Join-Path $stage 'go') -Force | Out-Null
        Copy-Item -LiteralPath $source -Destination (Join-Path $stage ('go/' + $name))
        $toolchain += [ordered]@{ path = 'go/' + $name; sha256 = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash.ToLowerInvariant() }
    }
    Write-Json (Join-Path $stage 'manifest.json') ([ordered]@{
        schemaVersion = 1; goVersion = $version; goOS = $targetOS; goArch = $targetArch; cgoEnabled = $targetCgo
        goModSha256 = (Get-FileHash (Join-Path $PSScriptRoot 'go.mod') -Algorithm SHA256).Hash.ToLowerInvariant()
        goSumSha256 = (Get-FileHash (Join-Path $PSScriptRoot 'go.sum') -Algorithm SHA256).Hash.ToLowerInvariant()
        scope = 'Pinned modules owning packages in the target helper compilation dependency closure (go list -deps .); original license and NOTICE files are preserved.'
        toolchain = $toolchain; modules = $inventory
    })
    # A failed collection never becomes a successful package with incomplete notices.
    if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output -Recurse -Force }
    New-Item -ItemType Directory -Path ([IO.Path]::GetDirectoryName($output)) -Force | Out-Null
    Move-Item -LiteralPath $stage -Destination $output
} finally {
    $env:GOWORK = $oldWork
    $env:GOFLAGS = $oldFlags
    # This absolute, freshly generated child is the only recursive cleanup target.
    if ([IO.Path]::GetDirectoryName($temporary) -eq [IO.Path]::GetTempPath().TrimEnd('\')) {
        Remove-Item -LiteralPath $temporary -Recurse -Force
    }
}
