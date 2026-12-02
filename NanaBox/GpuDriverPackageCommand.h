// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HeadlessGuestQuery.h"
#include <Mile.Helpers.h>
#include <memory>
#include <set>

namespace NanaBox
{
inline nlohmann::json NormalizeGpuDriverPackageCommand(nlohmann::json const &request)
{
    using Json = nlohmann::json;
    if (!request.is_object() || !request.contains("Version") ||
        !request.at("Version").is_number_integer() || request.at("Version") != 1 ||
        !request.contains("Action") || !request.at("Action").is_string())
        throw winrt::hresult_invalid_argument(L"GPU package requests require integer Version 1 and an Action.");
    auto action = request.at("Action").get<std::string>();
    bool adapters = action == "Adapters", exporting = action == "Export";
    if (!adapters && !exporting && action != "Inspect")
        throw winrt::hresult_invalid_argument(L"GPU package Action must be Adapters, Inspect or Export.");
    for (auto const &[key, value] : request.items())
        if (key != "Version" && key != "Action" &&
            (adapters || (key != "TargetOs" && key != "Selection" && !(exporting && key == "ExpectedInventory"))))
            throw winrt::hresult_invalid_argument(L"The GPU package request contains an unsupported field.");
    if (request.size() != (adapters ? 2u : exporting ? 5u : 4u))
        throw winrt::hresult_invalid_argument(L"The GPU package request is missing a required field.");
    if (!adapters)
    {
        auto const &target = request.at("TargetOs");
        auto const &selection = request.at("Selection");
        if (!target.is_string() || (target != "Linux" && target != "Windows") ||
            !selection.is_object() || selection.size() != 2 || !selection.contains("All") ||
            !selection.at("All").is_boolean() || !selection.contains("Devices") || !selection.at("Devices").is_array())
            throw winrt::hresult_invalid_argument(L"Select Linux or Windows and an explicit GPU selection.");
        auto const &devices = selection.at("Devices");
        bool all = selection.at("All").get<bool>();
        if (devices.size() > 64 || (all && !devices.empty()) || (!all && devices.empty()))
            throw winrt::hresult_invalid_argument(L"Use All with an empty Devices list, or choose explicit devices.");
        for (auto const &device : devices)
        {
            if (!device.is_string()) throw winrt::hresult_invalid_argument();
            auto text = device.get<std::string>();
            if (text.empty() || text.size() > 4096 || text.find('\0') != text.npos)
                throw winrt::hresult_invalid_argument();
        }
        if (exporting)
        {
            if (!request.at("ExpectedInventory").is_string()) throw winrt::hresult_invalid_argument();
            auto fingerprint = request.at("ExpectedInventory").get<std::string>();
            if (fingerprint.size() != 64 || fingerprint.find_first_not_of("0123456789abcdef") != fingerprint.npos)
                throw winrt::hresult_invalid_argument(L"Export requires the fingerprint from a matching inspection.");
        }
    }
    Json arguments = request;
    arguments.erase("Version");
    arguments["Action"] = adapters ? "GpuDriverPackageAdapters" : exporting ? "GpuDriverPackageExport" : "GpuDriverPackageInspect";
    return arguments;
}

inline nlohmann::json ParseGpuDriverPackageCommand(std::string const &text)
{
    using Json = nlohmann::json;
    if (text.size() > 65536) throw winrt::hresult_invalid_argument(L"GPU package requests must fit in 64 KiB.");
    std::vector<std::set<std::string>> objects;
    auto request = Json::parse(text, [&](int depth, Json::parse_event_t event, Json &value) {
        if (depth > 16) throw winrt::hresult_invalid_argument(L"GPU package requests exceed the nesting limit.");
        if (event == Json::parse_event_t::object_start) objects.emplace_back();
        else if (event == Json::parse_event_t::key)
        {
            if (objects.empty() || !objects.back().emplace(value.get<std::string>()).second)
                throw winrt::hresult_invalid_argument(L"Duplicate JSON fields are not permitted.");
        }
        else if (event == Json::parse_event_t::object_end) objects.pop_back();
        return true;
    });
    return NormalizeGpuDriverPackageCommand(request);
}

// --gpu-driver-package-action <absolute request.json> <absolute new-response.json>
// Same dispatcher/admin/capability checks as the UI. No elevation or guest action.
inline int RunGpuDriverPackageCommand(std::wstring const &requestPath, std::wstring const &responsePath) noexcept
{
    using Json = nlohmann::json;
    winrt::handle source, response;
    std::unique_ptr<HeadlessGuestQuery::Paths> paths;
    bool validated = false, apartment = false;
    int code = 0;
    Json result;
    auto cleanup = Mile::ScopeExitTaskHandler([&]() { if (apartment) winrt::uninit_apartment(); });
    try
    {
        paths = std::make_unique<HeadlessGuestQuery::Paths>();
        auto input = HeadlessGuestQuery::Absolute(requestPath), output = HeadlessGuestQuery::Absolute(responsePath);
        if (!::_wcsicmp(input.c_str(), output.c_str()) ||
            ::_wcsicmp(std::filesystem::path(output).extension().c_str(), L".json"))
            throw winrt::hresult_invalid_argument(L"Use a separate new .json GPU package response.");
        paths->PinParents(input);
        paths->PinParents(output);
        source.attach(::CreateFileW(input.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (source.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        paths->ValidateFile(source.get());
        response.attach(::CreateFileW(output.c_str(), GENERIC_WRITE | READ_CONTROL | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (response.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        paths->ValidateFile(response.get());
        validated = true;
        LARGE_INTEGER size{};
        winrt::check_bool(::GetFileSizeEx(source.get(), &size));
        if (size.QuadPart < 0 || size.QuadPart > 65536)
            throw winrt::hresult_invalid_argument(L"GPU package requests must fit in 64 KiB.");
        auto request = ParseGpuDriverPackageCommand(HeadlessGuestQuery::Read(source.get()));
        auto action = request.at("Action").get<std::string>();
        request.erase("Action");
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartment = true;
        result = Json::parse(winrt::to_string(RunHostManagement(winrt::to_hstring(action), winrt::to_hstring(request.dump()))));
        if (!result.value("Success", false))
        {
            code = static_cast<int>(result.value("HResult", static_cast<std::uint32_t>(E_FAIL)));
            if (!code) code = static_cast<int>(E_FAIL);
        }
    }
    catch (winrt::hresult_error const &error)
    {
        code = static_cast<int>(error.code());
        result = {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(error.code())},
                  {"Error", winrt::to_string(error.message())}};
    }
    catch (std::exception const &)
    {
        code = static_cast<int>(E_INVALIDARG);
        result = {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(E_INVALIDARG)},
                  {"Error", "The GPU package request or response is invalid."}};
    }
    catch (...)
    {
        code = static_cast<int>(E_FAIL);
        result = {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(E_FAIL)},
                  {"Error", "The GPU package action failed."}};
    }
    try
    {
        if (validated) HeadlessGuestQuery::Write(response.get(), result, 8 * 1024 * 1024);
        else std::fprintf(stderr, "%s\n", result.dump().c_str());
    }
    catch (...)
    {
        std::fprintf(stderr, "%s\n", Json{{"Version", 1}, {"Success", false},
            {"HResult", static_cast<std::uint32_t>(E_FAIL)},
            {"Error", "The GPU package response could not be written; inspect retained packages before retrying."}}.dump().c_str());
        return static_cast<int>(E_FAIL);
    }
    return code;
}
}
