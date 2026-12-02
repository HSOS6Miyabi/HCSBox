// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeService.h"
#include "HeadlessGuestQuery.h"
#include <Mile.Helpers.h>

namespace NanaBox
{
// Administrative --manage-hcs-clone <request.json> <new-report.json>.
// Uses the same native typed dispatcher as resource management. The CLI does
// not elevate itself, accept native handles, or prepare host resources.
inline int RunHcsCloneCommand(std::wstring const& requestPath,std::wstring const& reportPath) noexcept
{
    using Json=nlohmann::json;winrt::handle report;bool validated=false,apartment=false;int code=0;Json result;
    auto cleanup=Mile::ScopeExitTaskHandler([&](){if(apartment)winrt::uninit_apartment();});
    try
    {
        HeadlessGuestQuery::Paths paths;
        auto input=HeadlessGuestQuery::Absolute(requestPath),output=HeadlessGuestQuery::Absolute(reportPath);
        if(!::_wcsicmp(input.c_str(),output.c_str())||::_wcsicmp(std::filesystem::path(output).extension().c_str(),L".json"))
            throw winrt::hresult_invalid_argument(L"Select a separate new .json clone report.");
        paths.PinParents(input);paths.PinParents(output);
        winrt::handle source(::CreateFileW(input.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,nullptr,
            OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(source.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();paths.ValidateFile(source.get());
        LARGE_INTEGER size{};winrt::check_bool(::GetFileSizeEx(source.get(),&size));
        if(size.QuadPart<0||size.QuadPart>65536)throw winrt::hresult_invalid_argument();
        auto request=Json::parse(HeadlessGuestQuery::Read(source.get()),[](int depth,Json::parse_event_t,Json&)
        {if(depth>16)throw winrt::hresult_invalid_argument();return true;});
        report.attach(::CreateFileW(output.c_str(),GENERIC_WRITE|READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
            nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(report.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();paths.ValidateFile(report.get());validated=true;
        winrt::init_apartment(winrt::apartment_type::multi_threaded);apartment=true;
        auto action=request.at("Action").get<std::string>();
        if(action!="HcsClone"&&action!="HcsCloneStatus"&&action!="CloneStopped"&&action!="CloneStoppedPlan")throw winrt::hresult_invalid_argument(L"Select a typed HCS clone service action.");
        result=ExecuteRuntimeServiceAction(request);
        if(!result.value("Success",false))
        {
            // The stopped-source broker retains its native HRESULT in Error;
            // owner-queue failures use HResult. Preserve either diagnostic.
            auto status=result.contains("HResult")?result.at("HResult"):result.value("Error",Json(E_FAIL));
            code=status.is_number_integer()?static_cast<int>(status.get<std::int32_t>()):static_cast<int>(E_FAIL);
            if(!code)code=static_cast<int>(E_FAIL);
        }
    }
    catch(winrt::hresult_error const& error)
    {code=static_cast<int>(error.code());result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(error.code())},{"Error",winrt::to_string(error.message())}};}
    catch(std::exception const& error)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)},{"Error",error.what()}};}
    catch(...)
    {code=static_cast<int>(E_FAIL);result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_FAIL)}};}
    try
    {
        if(validated)HeadlessGuestQuery::Write(report.get(),result,8*1024*1024);
        else std::fprintf(stderr,"%s\n",result.dump().c_str());
    }
    catch(...)
    {
        std::fprintf(stderr,"%s\n",Json{{"Version",1},{"Success",false},{"Error","The clone report could not be written. Inspect the retained clone journal before retrying."}}.dump().c_str());
        return static_cast<int>(E_FAIL);
    }
    return code;
}
}
