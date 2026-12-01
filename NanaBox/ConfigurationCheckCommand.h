// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HeadlessGuestQuery.h"
#include <Mile.Helpers.h>

namespace NanaBox
{
// The normal typed parser/serializer, without starting a VM, registering a
// service, opening guest disks or allocating network resources.
inline int RunConfigurationCheck(std::wstring const& configurationPath,std::wstring const& reportPath) noexcept
{
    using Json=nlohmann::json;
    winrt::handle report;bool reportValidated=false;int code=0;Json result;
    try
    {
        HeadlessGuestQuery::Paths paths;
        auto input=HeadlessGuestQuery::Absolute(configurationPath),output=HeadlessGuestQuery::Absolute(reportPath);
        if(!::_wcsicmp(input.c_str(),output.c_str())||::_wcsicmp(std::filesystem::path(output).extension().c_str(),L".json"))
            throw winrt::hresult_invalid_argument(L"Use a separate new .json configuration report.");
        paths.PinParents(input);paths.PinParents(output);
        winrt::handle source(::CreateFileW(input.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(source.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        paths.ValidateFile(source.get());
        report.attach(::CreateFileW(output.c_str(),GENERIC_WRITE|READ_CONTROL|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(report.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        paths.ValidateFile(report.get());reportValidated=true;
        auto text=HeadlessGuestQuery::Read(source.get());
        (void)Json::parse(text,[](int depth,Json::parse_event_t,Json&)
        {if(depth>64)throw winrt::hresult_invalid_argument(L"Configuration exceeds the nesting limit.");return true;});
        auto configuration=DeserializeConfiguration(text);
        auto normalized=SerializeConfiguration(configuration);
        auto roundTrip=DeserializeConfiguration(normalized);
        if(SerializeConfiguration(roundTrip)!=normalized)
            throw winrt::hresult_invalid_argument(L"The typed configuration does not have a stable round trip.");
        if(HeadlessGuestQuery::Read(source.get())!=text)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        result={{"Version",1},{"Success",true},{"ValidationScope","TypedConfiguration"},
            {"ConfigurationVersion",roundTrip.Version},{"RoundTripStable",true},
            {"ProcessorCount",roundTrip.ProcessorCount},{"MemorySizeMiB",roundTrip.MemorySize},
            {"ScsiControllerCount",roundTrip.ScsiControllers.size()},{"ScsiDeviceCount",roundTrip.ScsiDevices.size()},
            {"NetworkAdapterCount",roundTrip.NetworkAdapters.size()},{"HostAdmissionChecked",false},
            {"StorageContentChecked",false},{"ConfigurationModified",false}};
    }
    catch(winrt::hresult_error const& error)
    {code=static_cast<int>(error.code());result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(error.code())},{"Error",winrt::to_string(error.message())}};}
    catch(std::exception const& error)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)},{"Error",error.what()}};}
    catch(...)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)}};}
    try
    {
        if(reportValidated)HeadlessGuestQuery::Write(report.get(),result);
        else std::fprintf(stderr,"%s\n",result.dump().c_str());
    }
    catch(...)
    {
        std::fprintf(stderr,"%s\n",Json{{"Version",1},{"Success",false},{"Error","The configuration report could not be written."}}.dump().c_str());
        return static_cast<int>(E_FAIL);
    }
    return code;
}
}
