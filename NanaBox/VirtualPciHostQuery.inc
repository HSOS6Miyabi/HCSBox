// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included once by HostCompute.cpp after the fixed RunHostScript implementation.
std::string NanaBox::QueryVirtualPciHostAssignableDevices(std::vector<std::string> const& paths)
{
    if (paths.size() > 256) throw winrt::hresult_invalid_argument(L"Too many Virtual PCI identity queries.");
    auto request = nlohmann::json::array();
    for (auto const& path : paths)
    {
        if (path.empty() || path.size() > 32767 || path.find('\0') != path.npos)
            throw winrt::hresult_invalid_argument(L"Invalid Virtual PCI PnP identity query.");
        request.push_back(path);
    }
    auto wide = winrt::to_hstring(request.dump());
    auto encoded = EncodeHostCommand(wide.c_str(), wide.size() * sizeof(wchar_t));
    // The only dynamic script fragment is base64 of JSON data; no request path
    // is parsed as PowerShell syntax. Module and executable use system paths.
    std::wstring script = L"$requested=ConvertFrom-Json ([Text.Encoding]::Unicode.GetString([Convert]::FromBase64String('";
    script += encoded;
    script += LR"PS(')))
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$modulePath=[IO.Path]::Combine([Environment]::SystemDirectory,'WindowsPowerShell\v1.0\Modules\Hyper-V\Hyper-V.psd1')
if(-not [IO.File]::Exists($modulePath)){throw 'The system Hyper-V assignable-device provider is not installed.'}
$module=Import-Module -Name $modulePath -PassThru -Force -ErrorAction Stop
$command=$module.ExportedCommands['Get-VMHostAssignableDevice']
if($null -eq $command){throw 'The system Hyper-V provider has no assignable-device query.'}
$items=@(foreach($path in @($requested)){
    $matches=@(& $command -InstancePath ([string]$path) -ErrorAction Stop)
    $type=''
    if($matches.Count -eq 1){$type=$matches[0].GetType().FullName}
    [pscustomobject]@{InstancePath=[string]$path;MatchCount=[int]$matches.Count;ResultType=$type}
})
[pscustomobject]@{Provider='Hyper-V.Get-VMHostAssignableDevice';Items=$items}|ConvertTo-Json -Depth 8 -Compress
)PS";
    return nlohmann::json::parse(RunHostScript(script, 45000, true, 2 * 1024 * 1024)).dump();
}
