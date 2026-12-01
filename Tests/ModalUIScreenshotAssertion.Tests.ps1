$ErrorActionPreference = 'Stop'
$sourcePath = Join-Path $PSScriptRoot 'ModalUI.ps1'
$tokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($sourcePath,[ref]$tokens,[ref]$parseErrors)
if ($parseErrors.Count) { throw "ModalUI parse failure: $($parseErrors[0].Message)" }
$matches = $ast.FindAll({param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Assert-NanaBoxDialogScreenshot'},$true)
if ($matches.Count -ne 1) { throw "Expected one actual assertion function; found $($matches.Count)" }
Invoke-Expression $matches[0].Extent.Text

function Assert([bool]$condition,[string]$message) { if (-not $condition) { throw $message } }
function New-Png([string]$path,[int]$width,[int]$height,[System.Drawing.Color]$color,[bool]$transparent=$false) {
    $bitmap = [System.Drawing.Bitmap]::new($width,$height,[System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        for ($y=0;$y -lt $height;$y++) { for ($x=0;$x -lt $width;$x++) { $bitmap.SetPixel($x,$y,$color) } }
        $bitmap.Save($path,[System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
}
function Assert-Pass([string]$path,[string]$case) {
    Assert-NanaBoxDialogScreenshot $path
    Write-Output "PASS accepted: $case"
}
function Assert-Fail([string]$path,[string]$case) {
    $failed = $false
    try { Assert-NanaBoxDialogScreenshot $path } catch { $failed = $true }
    Assert $failed "Expected rejection: $case"
    Write-Output "PASS rejected: $case"
}

Add-Type -AssemblyName System.Drawing
$directory = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-ScreenshotAssertion-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $directory | Out-Null
try {
    $transparent = Join-Path $directory 'transparent.png'
    $black = Join-Path $directory 'black.png'
    $single = Join-Path $directory 'single-nonblack.png'
    $corrupt = Join-Path $directory 'corrupt.png'
    New-Png $transparent 3 2 ([System.Drawing.Color]::FromArgb(0,0,0,0))
    New-Png $black 4 3 ([System.Drawing.Color]::Black)
    New-Png $single 1 1 ([System.Drawing.Color]::FromArgb(255,0,1,0))
    [IO.File]::WriteAllBytes($corrupt,[byte[]](0x4E,0x6F,0x74,0x50,0x4E,0x47))
    Assert-Fail $transparent 'fully transparent PNG'
    Assert-Fail $black 'fully opaque black PNG'
    Assert-Pass $single 'single visible non-black pixel'
    Assert-Fail $corrupt 'corrupt PNG bytes'
} finally {
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    $resolvedDirectory = [IO.Path]::GetFullPath($directory)
    if (-not $resolvedDirectory.StartsWith($tempRoot,[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($resolvedDirectory) -notlike 'NanaBox-ScreenshotAssertion-*') {
        throw "Refusing to clean a path outside this test's owned temp directory: $resolvedDirectory"
    }
    Remove-Item -LiteralPath $resolvedDirectory -Recurse -Force
}
Write-Output 'PASS: actual screenshot assertion function offline classification'
