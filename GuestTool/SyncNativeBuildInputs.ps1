#requires -Version 7.0
[CmdletBinding()]
param([ValidateSet('x64','ARM64')][string]$Architecture = 'x64')

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$stateDirectory = Join-Path $repository 'Output/Objects/NativeInputState'
New-Item -ItemType Directory -Path $stateDirectory -Force | Out-Null
$statePath = Join-Path $stateDirectory ($Architecture + '.json')
$gate = [IO.File]::Open((Join-Path $stateDirectory ($Architecture + '.lock')),
    [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    $previous = @{}
    if (Test-Path -LiteralPath $statePath -PathType Leaf) {
        try {
            $saved = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json -AsHashtable
            if ($saved.Version -eq 1 -and $saved.Inputs -is [Collections.IDictionary]) { $previous = $saved.Inputs }
        } catch { $previous = @{} } # An unreadable cache requires fresh dependency timestamps.
    }
    $extensions = @('.cpp','.c','.h','.hpp','.inl','.idl','.xaml','.resw','.rc','.def',
        '.manifest','.vcxproj','.filters','.targets','.props','.go','.mod','.sum')
    $inputs = @(foreach ($name in @('NanaBox','GuestTool','OciLayerImport')) {
        Get-ChildItem -LiteralPath (Join-Path $repository $name) -Recurse -File |
            Where-Object { $_.Extension -in $extensions -and $_.Name -notlike '*_test.go' -and
                -not ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) }
    })
    $stamp = [DateTime]::UtcNow
    # The exposed source revision must be newer than already-built objects,
    # including outputs copied from another machine with a future timestamp.
    foreach ($directory in @("Output/Objects/Release/NanaBox/$Architecture", "Output/Binaries/Release/$Architecture")) {
        $path = Join-Path $repository $directory
        if (Test-Path -LiteralPath $path -PathType Container) {
            foreach ($file in Get-ChildItem -LiteralPath $path -Recurse -File |
                Where-Object { $_.Extension -in @('.obj','.pch','.exe') }) {
                if ($file.LastWriteTimeUtc -ge $stamp) { $stamp = $file.LastWriteTimeUtc.AddSeconds(2) }
            }
        }
    }
    $next = @{}
    $changed = 0
    foreach ($file in $inputs) {
        $relative = [IO.Path]::GetRelativePath($repository, $file.FullName).Replace('\','/')
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        $old = $previous[$relative]
        $ticks = 0L
        $known = $old -and $old.SHA256 -eq $hash -and
            [long]::TryParse([string]$old.ExposedUtcTicks, [ref]$ticks) -and
            $ticks -gt 0 -and $ticks -le [DateTime]::MaxValue.Ticks
        $exposed = if ($known) { [DateTime]::new($ticks, [DateTimeKind]::Utc) } else { [DateTime]::MinValue }
        if (-not $known) {
            $exposed = $stamp
            [IO.File]::SetLastWriteTimeUtc($file.FullName, $exposed)
            ++$changed
        } elseif ($file.LastWriteTimeUtc -lt $exposed.ToUniversalTime()) {
            # Copying identical bytes must not erase an earlier invalidation
            # after an interrupted build which has not rebuilt every object.
            [IO.File]::SetLastWriteTimeUtc($file.FullName, $exposed.ToUniversalTime())
            ++$changed
        }
        $next[$relative] = @{ SHA256=$hash; ExposedUtcTicks=$exposed.Ticks }
    }
    $temporary = $statePath + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::WriteAllText($temporary, (@{Version=1;Inputs=$next} | ConvertTo-Json -Depth 5),
            [Text.UTF8Encoding]::new($false))
        [IO.File]::Move($temporary, $statePath, $true)
    } finally {
        if (Test-Path -LiteralPath $temporary -PathType Leaf) { Remove-Item -LiteralPath $temporary -Force }
    }
    Write-Verbose "Native input freshness: $changed timestamps updated; $($inputs.Count) content hashes recorded."
} finally { $gate.Dispose() }
