// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GpuDriverInventoryWmi.h"
#include <Mile.Json.h>
#include <wincrypt.h>
#include <vector>
#include <string_view>
#pragma comment(lib, "crypt32.lib")

namespace NanaBox::GpuInventoryWmi
{
inline std::wstring AssociationScript(std::wstring const &deviceId)
{
    auto query = AssociationQuery(deviceId);
    // Use the proven Dependent-only projection. Antecedent is an exact
    // filter over the selected SetupAPI device identity, not an object to
    // hydrate using Win32_PnPSignedDriver's incompatible schema key.
    auto payload = nlohmann::json{{"DeviceId", winrt::to_string(deviceId)},
        {"Query", winrt::to_string(query)}}.dump();
    DWORD size = 0;
    auto bytes = reinterpret_cast<BYTE const *>(payload.data());
    winrt::check_bool(::CryptBinaryToStringW(bytes, static_cast<DWORD>(payload.size()),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size));
    std::wstring encoded(size, L'\0');
    winrt::check_bool(::CryptBinaryToStringW(bytes, static_cast<DWORD>(payload.size()),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &size));
    encoded.resize(size);
    if (!encoded.empty() && encoded.back() == L'\0') encoded.pop_back();
    // Only base64 JSON data is substituted. The executable and script are fixed.
    std::wstring script = L"$env:PSModulePath=[IO.Path]::Combine([Environment]::SystemDirectory,'WindowsPowerShell\\v1.0\\Modules');"
        L"$request=Microsoft.PowerShell.Utility\\ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('";
    script += encoded + L"')));\n";
    script += LR"CIM(
$ErrorActionPreference='Stop'
$stage='CIM association query'
$completed=0
try {
    $stage='system CIM module initialization'
    Import-Module -Name ([IO.Path]::Combine([Environment]::SystemDirectory,'WindowsPowerShell\v1.0\Modules\CimCmdlets\CimCmdlets.psd1')) -ErrorAction Stop
    $stage='CIM association query'
    $files=[Collections.Generic.List[object]]::new()
    # The fixed native query binds this exact selected SetupAPI identity in
    # the Antecedent filter. Do not project or hydrate the driver reference:
    # its DeviceID path disagrees with the provider's inherited Name key.
    CimCmdlets\Get-CimInstance -Namespace root\cimv2 -Query ([string]$request.Query) -OperationTimeoutSec 20 -ErrorAction Stop | ForEach-Object {
        $stage='CIM association typed reference'
        if($completed -ge 4096){throw 'InventoryBound'}
        $dependent=$_.CimInstanceProperties['Dependent']
        if(!$dependent -or $dependent.CimType.ToString() -ne 'Reference'){throw 'ReferenceType'}
        $file=$dependent.Value
        if($file.CimSystemProperties.ClassName -ine 'CIM_DataFile'){throw 'ReferenceClass'}
        $stage='CIM local namespace validation'
        foreach($reference in @($file)){
            $namespace=([string]$reference.CimSystemProperties.Namespace).Replace('/','\')
            if($namespace -ine 'root\cimv2'){throw 'ReferenceNamespace'}
            $server=[string]$reference.CimSystemProperties.ServerName
            if($server -and $server -ne '.' -and $server -ine 'localhost' -and $server -ine [Environment]::MachineName){throw 'RemoteReference'}
        }
        $stage='CIM file Name validation'
        $name=$file.CimInstanceProperties['Name']
        if(!$name -or $name.CimType.ToString() -ne 'String' -or !($name.Value -is [string]) -or !$name.Value -or $name.Value.Length -gt 32767){throw 'NameType'}
        $files.Add([ordered]@{Class='CIM_DataFile';Namespace='root\cimv2';Server=[string]$file.CimSystemProperties.ServerName;Name=[string]$name.Value})
        $completed++
    }
    if(!$completed){$stage='CIM empty selected association';throw 'EmptyAssociation'}
    $stage='CIM result serialization'
    $result=ConvertTo-Json -InputObject ([ordered]@{Version=1;DeviceId=[string]$request.DeviceId;Files=@($files.ToArray())}) -Depth 5 -Compress
    if([Text.Encoding]::UTF8.GetByteCount($result) -gt 2097152){throw 'OutputBound'}
    [Console]::WriteLine($result)
    exit 0
} catch {
    # Fixed stage and numeric result only; provider text may contain local paths.
    $diagnostic='GPU inventory '+$stage+' failed; completed='+$completed+'; PSVersionMajor='+[int]$PSVersionTable.PSVersion.Major
    $exception=$_.Exception
    for($level=0;$exception -and $level -lt 4;$level++){
        $diagnostic+='; exception'+$level+'HResult='+[uint32]($exception.HResult -band 4294967295L)
        try {
            if($exception.PSObject.Properties['NativeErrorCode']){
                $diagnostic+='; exception'+$level+'NativeErrorCode='+[uint32]$exception.NativeErrorCode
            }
            if($exception.PSObject.Properties['StatusCode']){
                $diagnostic+='; exception'+$level+'StatusCode='+[uint32]$exception.StatusCode
            }
            if($exception.PSObject.Properties['ErrorData'] -and $exception.ErrorData){
                $status=$exception.ErrorData.CimInstanceProperties['CIMStatusCode']
                if($status -and $null -ne $status.Value){$diagnostic+='; exception'+$level+'CIMStatusCode='+[uint32]$status.Value}
            }
        } catch {}
        $exception=$exception.InnerException
    }
    if($diagnostic.Length -gt 480){$diagnostic=$diagnostic.Substring(0,480)}
    [Console]::Error.WriteLine($diagnostic)
    exit 1
}
)CIM";
    return script;
}
inline std::vector<std::wstring> FilesFromCimResult(std::string const &text, std::wstring const &deviceId)
{
    if (text.size() > 2097152) throw winrt::hresult_invalid_argument();
    auto result = nlohmann::json::parse(text);
    if (!result.is_object() || result.size() != 3 || !result.at("Version").is_number_integer() ||
        result.at("Version") != 1 || !result.at("DeviceId").is_string() ||
        ::_wcsicmp(winrt::to_hstring(result.at("DeviceId").get<std::string>()).c_str(), deviceId.c_str()) ||
        !result.at("Files").is_array() || result.at("Files").empty() || result.at("Files").size() > 4096)
        throw winrt::hresult_invalid_argument();
    auto returnedDevice = winrt::to_hstring(result.at("DeviceId").get<std::string>());
    if (returnedDevice.size() != deviceId.size() ||
        std::wstring_view(returnedDevice).find(L'\0') != std::wstring_view::npos)
        throw winrt::hresult_invalid_argument();
    std::vector<std::wstring> files;
    for (auto const &item : result.at("Files"))
    {
        if (!item.is_object() || item.size() != 4 || item.at("Class") != "CIM_DataFile" ||
            item.at("Namespace") != "root\\cimv2" || !item.at("Server").is_string() || !item.at("Name").is_string())
            throw winrt::hresult_invalid_argument();
        auto server = winrt::to_hstring(item.at("Server").get<std::string>());
        if (server.size() > 255 || std::wstring_view(server).find_first_of(L"\\/:\"'=,") != std::wstring_view::npos)
            throw winrt::hresult_invalid_argument();
        auto name = item.at("Name").get<std::string>();
        auto nameString = winrt::to_hstring(name);
        auto wide = std::wstring(nameString.c_str(), nameString.size());
        auto prefix = server.empty() ? std::wstring(L"root\\cimv2:") :
            L"\\\\" + std::wstring(server.c_str(), server.size()) + L"\\root\\cimv2:";
        files.push_back(FileFromReference(prefix + L"CIM_DataFile.Name=" + Quoted(wide, L'"')));
    }
    return files;
}
}
