param([string]$Installer)
$ErrorActionPreference = 'Stop'
$expected = '36ce01f9eedbbe6842b7fb4bedc79d7d4f71983e8aceb6877b46a07b331c7e19'
$temporary = $false
if (-not $Installer) {
    $Installer = Join-Path ([IO.Path]::GetTempPath()) ('WinFsp-' + [guid]::NewGuid().ToString('N') + '.msi')
    $temporary = $true
}
try {
    if ($temporary) {
        $releaseUri = 'https://github.com/winfsp/winfsp/releases/download/v2.2/winfsp-2.2.26323.msi'
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            # Ask the official release endpoint for a fresh redirect on every attempt.
            # Never replay the expiring signed URL returned by GitHub's asset service.
            $requestUri = $releaseUri + '?cacheBust=' + [guid]::NewGuid().ToString('N')
            try {
                Invoke-WebRequest -Uri $requestUri -OutFile $Installer -TimeoutSec 120 -ErrorAction Stop
                break
            } catch {
                $response = $_.Exception.Response
                # GitHub's stale signed redirects can fail with 618 (jwt:expired).
                # All other failures, and an exhausted retry budget, remain terminal.
                if (-not $response -or [int]$response.StatusCode -ne 618 -or $attempt -eq 3) { throw }
                if (Test-Path -LiteralPath $Installer) { Remove-Item -LiteralPath $Installer -Force }
                Write-Warning "WinFsp download received HTTP 618; requesting a fresh release redirect (attempt $($attempt + 1) of 3)."
                Start-Sleep -Seconds $attempt
            }
        }
    }
    $Installer = (Resolve-Path -LiteralPath $Installer).Path
    if ((Get-FileHash -LiteralPath $Installer -Algorithm SHA256).Hash -ne $expected) { throw 'WinFsp installer checksum mismatch.' }
    $process = Start-Process -FilePath msiexec.exe -ArgumentList @('/i',('"' + $Installer + '"'),'ADDLOCAL=ALL','/qn','/norestart') -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "WinFsp SDK installation failed: $($process.ExitCode)" }
} finally {
    if ($temporary -and (Test-Path -LiteralPath $Installer)) { Remove-Item -LiteralPath $Installer -Force }
}
