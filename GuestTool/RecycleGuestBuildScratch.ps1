function Send-GuestBuildScratchToRecycleBin {
    param([string]$Path, [string]$Parent, [string]$NamePattern)
    try {
        $absolute = [IO.Path]::GetFullPath($Path)
        $root = (Resolve-Path -LiteralPath $Parent -ErrorAction Stop).ProviderPath.TrimEnd('\')
        $resolved = (Resolve-Path -LiteralPath $absolute -ErrorAction Stop).ProviderPath
        if ($resolved -ine $absolute -or [IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -ine $root -or
            [IO.Path]::GetFileName($resolved) -cnotmatch $NamePattern) {
            throw "Unexpected build scratch path: $absolute"
        }
        for ($directory = [IO.DirectoryInfo]::new($resolved); $null -ne $directory; $directory = $directory.Parent) {
            if (-not $directory.Exists -or ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Unsafe build scratch path: $($directory.FullName)"
            }
        }
        foreach ($item in (Get-ChildItem -LiteralPath $resolved -Force -Recurse -ErrorAction Stop)) {
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Build scratch contains a reparse point: $($item.FullName)"
            }
        }
        if (-not [Environment]::UserInteractive) { throw 'The Windows Recycle Bin requires an interactive session.' }
        Add-Type -AssemblyName Microsoft.VisualBasic.Core -ErrorAction Stop
        [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory(
            $resolved,
            [Microsoft.VisualBasic.FileIO.UIOption]::OnlyErrorDialogs,
            [Microsoft.VisualBasic.FileIO.RecycleOption]::SendToRecycleBin)
    } catch { Write-Warning "Retained build scratch at $Path. $_" }
}
