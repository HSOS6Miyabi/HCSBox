// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <Mile.Json.h>
#include <memory>
#include <string>
#include <cstdint>

namespace NanaBox::GuestFilesystemInventoryRpc
{
    // Hosted by the SYSTEM runtime. The inventory procedure is read only;
    // ManagedShutdown has independent grants and accepts only graceful shutdown.
    class Server
    {
        struct State;
        std::unique_ptr<State> Value;
    public:
        Server(std::wstring const& Root,std::wstring const& ServiceName);
        ~Server();
        Server(Server const&)=delete;Server& operator=(Server const&)=delete;
    };
    nlohmann::json InspectManagedShutdown(std::wstring const& VmId);
    void SubmitManagedShutdown(nlohmann::json const& ExactTarget);
    nlohmann::json RequestPage(std::wstring const& ServiceName,std::uint32_t Offset);
    nlohmann::json RequestAll(std::wstring const& ServiceName);
    nlohmann::json RequestAll(std::wstring const& ServiceName,std::uint32_t BudgetMilliseconds);
    nlohmann::json RequestPage(std::wstring const& ServiceName,std::uint32_t Offset,std::uint32_t BudgetMilliseconds);
}
