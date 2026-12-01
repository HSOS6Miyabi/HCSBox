#define NOMINMAX
#include "NativeCheckpointListing.h"
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0;
    int Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (value) return;
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }

    template<class Action>
    bool Rejects(Action&& action)
    {
        try { action(); }
        catch (...) { return true; }
        return false;
    }

    Json Entry(unsigned number)
    {
        char id[37]{};
        std::snprintf(id, sizeof(id), "00000000-0000-0000-0000-%012u", number + 1);
        return {{"Id", id}, {"ParentId", ""}, {"Name", "entry-" + std::to_string(number)},
            {"CreatedUtc", "2026-01-01T00:00:00Z"}, {"Mode", "Standard"}};
    }

    Json Catalog(unsigned count, Json pending)
    {
        Json entries = Json::array();
        for (unsigned i = 0; i < count; ++i) entries.push_back(Entry(i));
        return {{"Revision", 7}, {"CurrentParentId", ""}, {"Policy", Json::object()},
            {"PendingOperation", std::move(pending)}, {"Checkpoints", std::move(entries)}};
    }

    Json Operation(std::string phase, std::uint64_t baseRevision = 7)
    {
        return {{"Id", "11111111-2222-4333-8444-555555555555"}, {"Kind", "Create"},
            {"Phase", std::move(phase)}, {"BaseRevision", baseRevision}};
    }

    Json Page(Json const& catalog, std::uint32_t offset, std::uint32_t count, bool complete)
    {
        Json entries = Json::array();
        auto end = (std::min)(static_cast<std::size_t>(offset + count), catalog.at("Checkpoints").size());
        for (std::size_t i = offset; i < end; ++i) entries.push_back(catalog.at("Checkpoints").at(i));
        return {{"Success", true}, {"Version", 1}, {"ListingVersion", 1}, {"Offset", offset},
            {"NextOffset", end}, {"Total", catalog.at("Checkpoints").size()}, {"Complete", complete},
            {"Catalog", {{"Revision", 7}, {"CurrentParentId", ""}, {"Policy", Json::object()},
                {"PendingOperation", catalog.at("PendingOperation")}, {"Checkpoints", std::move(entries)}}}};
    }

    void TestMalformedJournalProjection()
    {
        Check(Rejects([] { (void)Json::parse("{\"PendingOperation\":{\"Id\":"); }),
            "truncated journal JSON is rejected by the production JSON parser");
        Check(Rejects([] { (void)Json::parse("{\"PendingOperation\": [}"); }),
            "structurally damaged journal JSON is rejected by the production JSON parser");

        auto missingPhase = Catalog(1, Json{{"Id", "op"}, {"Kind", "Create"}, {"BaseRevision", 7}});
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(missingPhase, 0); }),
            "production projection rejects a pending record missing Phase");
        auto missingBaseRevision = Catalog(1, Json{{"Id", "op"}, {"Kind", "Create"}, {"Phase", "Prepared"}});
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(missingBaseRevision, 0); }),
            "production projection rejects a pending record missing BaseRevision");
        auto valid = Catalog(1, Operation("Prepared"));
        auto projected = NanaBox::BuildNativeCheckpointManagementPage(valid, 0).at("Catalog").at("PendingOperation");
        Check(projected == Operation("Prepared"), "production projection preserves approved pending journal identity fields");
    }

    void TestReplayConflictBetweenPages()
    {
        auto stable = Catalog(33, Operation("Prepared"));
        unsigned requests = 0;
        auto phaseConflict = Catalog(33, Operation("ConfigurationPublished"));
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages([&](Json const& request)
            {
                ++requests;
                auto offset = request.at("Offset").get<std::uint32_t>();
                return offset == 0 ? Page(stable, 0, 32, false) : Page(phaseConflict, 32, 1, true);
            }, []() -> std::uint32_t { return 1000; });
        }), "same operation ID replayed with a conflicting phase across pages is rejected");
        Check(requests == 2, "conflicting journal epoch aborts after the second page");

        auto revisionConflict = Catalog(33, Operation("Prepared", 8));
        requests = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages([&](Json const& request)
            {
                ++requests;
                auto offset = request.at("Offset").get<std::uint32_t>();
                return offset == 0 ? Page(stable, 0, 32, false) : Page(revisionConflict, 32, 1, true);
            }, []() -> std::uint32_t { return 1000; });
        }), "same operation ID replayed with a conflicting base revision is rejected");
        Check(requests == 2, "base-revision conflict aborts instead of returning a mixed catalog");

        auto noPending = Catalog(33, nullptr);
        auto complete = NanaBox::ReadAllNativeCheckpointManagementPages([&](Json const& request)
        {
            auto offset = request.at("Offset").get<std::uint32_t>();
            return offset == 0 ? Page(noPending, 0, 32, false) : Page(noPending, 32, 1, true);
        }, []() -> std::uint32_t { return 1000; });
        Check(complete.at("Checkpoints").size() == 33 && complete.at("PendingOperation").is_null(),
            "stable no-pending journal epoch is returned as one complete catalog");
    }
}

int main()
{
    try
    {
        TestMalformedJournalProjection();
        TestReplayConflictBetweenPages();
    }
    catch (std::exception const& error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED EXCEPTION: " << error.what() << '\n';
    }
    std::cout << "Native checkpoint journal boundary checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
