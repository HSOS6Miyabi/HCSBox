// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerManagement.h"
#include "HeadlessGuestQuery.h"
#include <Mile.Helpers.h>

namespace NanaBox
{
// Native administrative CLI. It calls the same typed storage dispatcher as
// the UI; it is not an RPC protocol, shell command or native-handle interface.
inline int RunHcsLayerCommand(std::wstring const& requestPath,std::wstring const& reportPath) noexcept
{
    using Json=nlohmann::json;
    winrt::handle report;bool reportValidated=false,apartment=false;int code=0;Json result;
    auto uninitialize=Mile::ScopeExitTaskHandler([&](){if(apartment)winrt::uninit_apartment();});
    try
    {
        HeadlessGuestQuery::Paths paths;
        auto input=HeadlessGuestQuery::Absolute(requestPath),output=HeadlessGuestQuery::Absolute(reportPath);
        if(!::_wcsicmp(input.c_str(),output.c_str())||::_wcsicmp(std::filesystem::path(output).extension().c_str(),L".json"))
            throw winrt::hresult_invalid_argument(L"Use a separate new .json storage report.");
        paths.PinParents(input);paths.PinParents(output);
        winrt::handle source(::CreateFileW(input.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(source.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        paths.ValidateFile(source.get());
        LARGE_INTEGER size{};winrt::check_bool(::GetFileSizeEx(source.get(),&size));
        if(size.QuadPart<0||size.QuadPart>65536)throw winrt::hresult_invalid_argument(L"Storage requests must fit in 64 KiB.");
        auto request=Json::parse(HeadlessGuestQuery::Read(source.get()),[](int depth,Json::parse_event_t,Json&)
        {if(depth>16)throw winrt::hresult_invalid_argument(L"Storage requests exceed the nesting limit.");return true;});
        // CREATE_NEW prevents overwriting either an old result or a path alias
        // of the request. Hold both validated files throughout the operation.
        report.attach(::CreateFileW(output.c_str(),GENERIC_WRITE|READ_CONTROL|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(report.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        paths.ValidateFile(report.get());reportValidated=true;
        winrt::init_apartment(winrt::apartment_type::multi_threaded);apartment=true;
        result=HcsLayers::Execute(request);
        if(!result.value("Success",false))
        {code=static_cast<int>(result.value("HResult",static_cast<std::uint32_t>(E_FAIL)));if(!code)code=static_cast<int>(E_FAIL);}
    }
    catch(winrt::hresult_error const& error)
    {code=static_cast<int>(error.code());result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(error.code())},{"Error",winrt::to_string(error.message())}};}
    catch(std::exception const& error)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)},{"Error",error.what()}};}
    catch(...)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)}};}
    try
    {
        if(reportValidated)HeadlessGuestQuery::Write(report.get(),result,8*1024*1024);
        else std::fprintf(stderr,"%s\n",result.dump().c_str());
    }
    catch(...)
    {
        std::fprintf(stderr,"%s\n",Json{{"Version",1},{"Success",false},{"Error","The storage report could not be written; inspect the catalog before retrying."}}.dump().c_str());
        return static_cast<int>(E_FAIL);
    }
    return code;
}
}
