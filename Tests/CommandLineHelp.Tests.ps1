[CmdletBinding()]
param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Run this test with PowerShell 7.' }
$exe = (Get-Item -LiteralPath $Executable).FullName

function Invoke-Help([string[]]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($exe)
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(10000)) {
            $process.Kill()
            throw 'Help failed to exit promptly.'
        }
        [pscustomobject]@{
            ExitCode = $process.ExitCode
            Stdout = $stdout.GetAwaiter().GetResult()
            Stderr = $stderr.GetAwaiter().GetResult()
        }
    } finally { $process.Dispose() }
}

foreach ($option in @('--help', '-h', '/?', '?', '--HELP', '-H')) {
    $result = Invoke-Help @($option)
    if ($result.ExitCode -ne 0 -or $result.Stderr -ne '' -or
        $result.Stdout -notmatch '(?m)^Usage:\s*$' -or
        $result.Stdout -notmatch '--check-config <input\.7b> <new-report\.json>' -or
        $result.Stdout -notmatch 'no UAC or VM') {
        throw "Help did not return the expected ordinary usage text: $option."
    }
}
$result = Invoke-Help @('--help', 'unexpected')
if ($result.ExitCode -ne 87 -or $result.Stdout -ne '' -or $result.Stderr -ne '') {
    throw 'Extra arguments to help did not fail directly with ERROR_INVALID_PARAMETER.'
}
Write-Output 'Command-line help passed (seven checks).'
