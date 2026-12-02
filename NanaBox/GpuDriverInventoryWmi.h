// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <wbemidl.h>
#include <wmiutils.h>
#include <winrt/base.h>
#include <string>
#include <cstdint>
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "oleaut32.lib")

namespace NanaBox::GpuInventoryWmi
{
inline std::wstring Quoted(std::wstring const &value, wchar_t quote)
{
    std::wstring result(1, quote);
    for (auto ch : value)
    {
        if (ch == L'\\' || ch == quote) result += L'\\';
        result += ch;
    }
    result += quote;
    return result;
}
inline std::wstring AssociationQuery(std::wstring const &deviceId)
{
    if (deviceId.empty() || deviceId.size() > 4096 || deviceId.find(L'\0') != deviceId.npos)
        throw winrt::hresult_invalid_argument();
    // Query the documented association provider directly. DeviceID is not a
    // schema key of Win32_PnPSignedDriver, so ASSOCIATORS OF an invented
    // DeviceID object path fails before this provider can resolve the device.
    auto reference = L"Win32_PnPSignedDriver.DeviceID=" + Quoted(deviceId, L'"');
    return L"SELECT Dependent FROM Win32_PnPSignedDriverCIMDataFile WHERE Antecedent=" + Quoted(reference, L'\'');
}
inline std::wstring FileFromReferenceCore(std::wstring const &reference, wchar_t const *&stage)
{
    stage = L"input bounds";
    if (reference.empty() || reference.size() > 65536 || reference.find(L'\0') != reference.npos)
        throw winrt::hresult_invalid_argument();
    stage = L"parser creation";
    winrt::com_ptr<IWbemPath> parsed;
    winrt::check_hresult(::CoCreateInstance(CLSID_WbemDefPath, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IWbemPath), parsed.put_void()));
    stage = L"reference syntax";
    winrt::check_hresult(parsed->SetText(WBEMPATH_CREATE_ACCEPT_ALL, reference.c_str()));
    stage = L"class validation";
    wchar_t className[64]{};
    ULONG length = ARRAYSIZE(className);
    winrt::check_hresult(parsed->GetClassName(&length, className));
    if (::_wcsicmp(className, L"CIM_DataFile")) throw winrt::hresult_invalid_argument();
    stage = L"scope and namespace counts";
    ULONG scopes = 0, namespaces = 0;
    winrt::check_hresult(parsed->GetScopeCount(&scopes));
    winrt::check_hresult(parsed->GetNamespaceCount(&namespaces));
    // IWbemPath counts the final class instance as scope zero. Accept that
    // one scope only, with the same typed class/key as the overall reference.
    if (scopes != 1 || (namespaces != 0 && namespaces != 2)) throw winrt::hresult_invalid_argument();
    stage = L"class scope validation";
    winrt::com_ptr<IWbemPathKeyList> scopeKeys;
    wchar_t scopeClass[64]{};
    length = ARRAYSIZE(scopeClass);
    winrt::check_hresult(parsed->GetScope(0, &length, scopeClass, scopeKeys.put()));
    if (::_wcsicmp(scopeClass, className)) throw winrt::hresult_invalid_argument();
    ULONG scopeCount = 0;
    winrt::check_hresult(scopeKeys->GetCount(&scopeCount));
    if (scopeCount != 1) throw winrt::hresult_invalid_argument();
    stage = L"namespace validation";
    if (namespaces)
    {
        for (ULONG index = 0; index < 2; ++index)
        {
            wchar_t name[64]{};
            length = ARRAYSIZE(name);
            winrt::check_hresult(parsed->GetNamespaceAt(index, &length, name));
            if (::_wcsicmp(name, index == 0 ? L"root" : L"cimv2"))
                throw winrt::hresult_invalid_argument();
        }
    }
    stage = L"local server validation";
    ULONGLONG info = 0;
    winrt::check_hresult(parsed->GetInfo(0, &info));
    if (info & WBEMPATH_INFO_HAS_MACHINE_NAME)
    {
        wchar_t server[256]{}, local[256]{};
        length = ARRAYSIZE(server);
        winrt::check_hresult(parsed->GetServer(&length, server));
        DWORD localLength = ARRAYSIZE(local);
        winrt::check_bool(::GetComputerNameW(local, &localLength));
        if (::_wcsicmp(server, local) && ::_wcsicmp(server, L".") && ::_wcsicmp(server, L"localhost"))
            throw winrt::hresult_invalid_argument();
    }
    stage = L"Name key validation";
    winrt::com_ptr<IWbemPathKeyList> keys;
    winrt::check_hresult(parsed->GetKeyList(keys.put()));
    ULONG count = 0;
    winrt::check_hresult(keys->GetCount(&count));
    if (count != 1) throw winrt::hresult_invalid_argument();
    wchar_t keyName[64]{};
    length = ARRAYSIZE(keyName);
    VARIANT value;
    ::VariantInit(&value);
    struct Clear { VARIANT &Value; ~Clear() { ::VariantClear(&Value); } } clear{value};
    ULONG type = 0;
    winrt::check_hresult(keys->GetKey2(0, 0, &length, keyName, &value, &type));
    if (::_wcsicmp(keyName, L"Name") || type != CIM_STRING || value.vt != VT_BSTR || !value.bstrVal)
        throw winrt::hresult_invalid_argument();
    stage = L"scope key agreement";
    wchar_t scopeKeyName[64]{};
    length = ARRAYSIZE(scopeKeyName);
    VARIANT scopeValue;
    ::VariantInit(&scopeValue);
    Clear clearScope{scopeValue};
    ULONG scopeType = 0;
    winrt::check_hresult(scopeKeys->GetKey2(0, 0, &length, scopeKeyName, &scopeValue, &scopeType));
    if (::_wcsicmp(scopeKeyName, keyName) || scopeType != type || scopeValue.vt != VT_BSTR ||
        !scopeValue.bstrVal || ::SysStringLen(scopeValue.bstrVal) != ::SysStringLen(value.bstrVal) ||
        std::wstring(scopeValue.bstrVal, ::SysStringLen(scopeValue.bstrVal)) !=
            std::wstring(value.bstrVal, ::SysStringLen(value.bstrVal)))
        throw winrt::hresult_invalid_argument();
    stage = L"absolute file path validation";
    std::wstring file(value.bstrVal, ::SysStringLen(value.bstrVal));
    if (file.size() < 4 || file.size() > 32767 ||
        !((file[0] >= L'A' && file[0] <= L'Z') || (file[0] >= L'a' && file[0] <= L'z')) ||
        file[1] != L':' || file[2] != L'\\' || file.find(L':', 2) != file.npos || file.find(L'\0') != file.npos)
        throw winrt::hresult_invalid_argument();
    // This is discovery only: AddAssociatedFiles still constrains all paths
    // to verified Windows-relative rules, and the exporter pins trusted files.
    return file;
}
inline std::wstring FileFromReference(std::wstring const &reference)
{
    wchar_t const *stage = L"input bounds";
    try { return FileFromReferenceCore(reference, stage); }
    catch (winrt::hresult_error const &error)
    {
        // Only fixed stage labels and numeric status are exposed. Provider
        // references, local filenames and device identities stay private.
        throw winrt::hresult_error(error.code(), std::wstring(L"GPU file reference: ") + stage +
            L" failed; HRESULT=" + std::to_wstring(static_cast<std::uint32_t>(error.code())));
    }
}
}
