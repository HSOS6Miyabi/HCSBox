$ErrorActionPreference = 'Stop'
$source = Join-Path (Split-Path -Parent $PSScriptRoot) 'NanaBox'
[xml]$en = [IO.File]::ReadAllText((Join-Path $source 'Strings\en\VirtualMachineSettingsPage.resw'))
[xml]$zh = [IO.File]::ReadAllText((Join-Path $source 'Strings\zh-Hans\VirtualMachineSettingsPage.resw'))
$header = [IO.File]::ReadAllText((Join-Path $source 'SettingsText.h'))
$strings = $header.Substring(0,$header.IndexOf('inline constexpr Binding'))
$noticeKey = 'GuestFilesystemAccessWriteNote'
$notice = [regex]::Matches($strings, '\{L"GuestFilesystemAccessWriteNote",\s*L"([^"\\]*)",\s*L"([^"\\]*)"\}')
$english = $en.SelectNodes("/root/data[@name='$noticeKey']/value")
$chinese = $zh.SelectNodes("/root/data[@name='$noticeKey']/value")
if ($notice.Count -ne 1 -or $english.Count -ne 1 -or $chinese.Count -ne 1 -or
    $notice[0].Groups[1].Value -cne $english[0].InnerText -or
    $notice[0].Groups[2].Value -cne $chinese[0].InnerText) {
    throw 'Compiled guest filesystem access notice differs from bilingual RESW'
}
Write-Host 'PASS: guest filesystem access notice matches both localized resource values; text only.'
