#define main NanaBoxGuestToolOriginalMain
#include "../GuestTool/GuestTool.cpp"
#undef main

namespace
{
    Json FramedCall(Agent& agent, Json const& request)
    {
        int pair[2]{};
        Require(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0,
            "socketpair failed");
        Socket client(pair[0]), server(pair[1]);
        std::exception_ptr failure;
        std::thread worker([&]
        {
            try { Handle(server.Value, agent); }
            catch (...) { failure = std::current_exception(); }
        });
        Json response;
        try
        {
            auto deadline = Mono::now() + std::chrono::seconds(3);
            Send(client.Value, request, deadline);
            response = Receive(client.Value, deadline);
        }
        catch (...) { worker.join(); throw; }
        worker.join();
        if (failure) std::rethrow_exception(failure);
        return response;
    }

    void CheckReply(Json const& reply, std::string const& scope, bool fullDiagnostics)
    {
        Require(reply.value("Success", false), "GuestLifecycle query failed");
        auto const& data = reply.at("Data");
        Require(data.value("Supported", false), "GuestLifecycle query is not supported");
        Require(data.value("ReadOnly", false), "GuestLifecycle query is not read-only");
        Require(data.value("ObservationScope", std::string()) == scope,
            "GuestLifecycle observation scope mismatch");
        Require(data.contains("GuestToolShutdown"), "Shutdown status is missing");
        Require(data.contains("ShutdownIntegrationDeviceExposed"),
            "Shutdown device status is missing");
        Require(data.contains("ShutdownIntegrationDriverBound"),
            "Shutdown driver status is missing");
        Require(data.value("ShutdownCommandExecuted", true) == false,
            "A query executed a shutdown command");
        Require(data.contains("DeviceCapabilities") == fullDiagnostics,
            "Device diagnostic inclusion mismatch");
        Require(data.contains("GpuUserMode") == fullDiagnostics,
            "GPU diagnostic inclusion mismatch");
        Require(data.contains("ServiceCapabilities") == fullDiagnostics,
            "Service diagnostic inclusion mismatch");
        Require(data.contains("OfflineGpuPackage") == fullDiagnostics,
            "Offline GPU diagnostic inclusion mismatch");
    }
}

int main()
{
    try
    {
        Agent agent({}, false, false, {}, false, false, true);
        auto shutdownQuery = Request("GuestLifecycle", "QueryShutdown");
        auto fullQuery = Request("GuestLifecycle", "Query");

        CheckReply(agent.Dispatch(shutdownQuery), "Shutdown", false);
        CheckReply(agent.Dispatch(fullQuery), "PlatformDiagnostics", true);
        CheckReply(FramedCall(agent, shutdownQuery), "Shutdown", false);
        CheckReply(FramedCall(agent, fullQuery), "PlatformDiagnostics", true);

        std::cout << "GuestLifecycle QueryShutdown and full Query protocol checks passed\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "GuestLifecycle query test failed: " << error.what() << '\n';
        return 1;
    }
}
