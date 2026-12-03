// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <winrt/base.h>
#include <Mile.Helpers.CppWinRT.h>
#include <Mile.Json.h>
#include <cstdint>
#include <string>
#include <utility>

namespace NanaBox::RuntimeErrors
{
    // Context is owned by the exception, never TLS. Supply fixed public labels,
    // never request values, configuration, credentials or filesystem paths.
    struct Error : winrt::hresult_error
    {
        std::string Operation, Stage, NativeApi;
        Error(winrt::hresult_error const& error, std::string operation, std::string stage, std::string nativeApi) :
            winrt::hresult_error(error.code(), error.message()), Operation(std::move(operation)),
            Stage(std::move(stage)), NativeApi(std::move(nativeApi)) {}
    };

    [[noreturn]] inline void Rethrow(char const* operation, char const* stage, char const* nativeApi = "")
    {
        try { throw; }
        catch (Error const& error)
        {
            throw Error(error, error.Operation.empty() ? operation : error.Operation, error.Stage.empty() ? stage : error.Stage,
                error.NativeApi.empty() ? nativeApi : error.NativeApi);
        }
        catch (...) { throw Error(Mile::WinRT::ToHResultError(), operation, stage, nativeApi); }
    }

    // Also used for untrusted/older wire peers: bounded single-line labels only.
    inline std::string Label(nlohmann::json const& value)
    {
        if (!value.is_string()) return {};
        auto text=value.get<std::string>();
        if (text.empty() || text.size()>96) return {};
        for (unsigned char ch : text)
            if (!((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||
                ch==' '||ch=='_'||ch=='-'||ch=='.'||ch=='('||ch==')')) return {};
        return text;
    }

    inline nlohmann::json CurrentResponse()
    {
        auto error=Mile::WinRT::ToHResultError();
        nlohmann::json response={{"Success",false},{"HResult",static_cast<std::uint32_t>(error.code())},
            {"Message",winrt::to_string(error.message())}};
        try { throw; }
        catch (Error const& detail)
        {
            for (auto const& item : {std::make_pair("Operation",detail.Operation),
                std::make_pair("Stage",detail.Stage),std::make_pair("NativeApi",detail.NativeApi)})
            { auto label=Label(item.second); if(!label.empty()) response[item.first]=label; }
        }
        catch (...) {}
        return response;
    }

    [[noreturn]] inline void ThrowResponse(nlohmann::json const& response)
    {
        auto read=[&](char const* key) { auto i=response.find(key);return i==response.end()?std::string():Label(*i); };
        throw Error(winrt::hresult_error(winrt::hresult(response.value("HResult",static_cast<std::uint32_t>(E_FAIL))),
            winrt::to_hstring(response.value("Message",std::string("Runtime operation failed.")))),
            read("Operation"),read("Stage"),read("NativeApi"));
    }

    inline winrt::hstring DisplayMessage(nlohmann::json const& response)
    {
        auto message=response.value("Message",std::string("Runtime operation failed."));
        for (auto key : {"Operation","Stage","NativeApi"})
        {
            auto i=response.find(key); if(i==response.end())continue;
            auto label=Label(*i); if(!label.empty())message+="\n"+std::string(key)+": "+label;
        }
        return winrt::to_hstring(message);
    }
}
