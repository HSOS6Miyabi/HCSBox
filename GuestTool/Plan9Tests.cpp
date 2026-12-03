#define NANABOX_PLAN9_TEST
#include "Plan9.cpp"
#include <cassert>

object share(const std::string &n, bool ro = false, bool automatic = true, int portNumber = 50001)
{
    return {{"Name", n}, {"ReadOnly", ro}, {"AutoMount", automatic}, {"Port", portNumber}};
}
object request(const char *action, object settings = {})
{
    return {{"Version", 1}, {"ResourceType", "Plan9Shares"}, {"RequestType", action}, {"Settings", settings}};
}
void expectFailure(const std::function<void()> &action)
{
    bool rejected = false;
    try
    {
        action();
    }
    catch (const std::exception &)
    {
        rejected = true;
    }
    assert(rejected);
}
Mount fakeMount(uint64_t id, const std::string &type, const std::string &sourceName, bool readOnly)
{
    Mount result{};
    result.id = id;
    result.type = type;
    result.source = sourceName;
    result.ro = readOnly;
    return result;
}
int main()
{
    assert(unescape("/media/Shared\\040Files") == "/media/Shared Files");
    for (const auto *n : {"", "..", "a/b", "a\\b", "a,b", "a:b", " x", "x\n"})
        expectFailure([&]() { descriptor(share(n)); });
    for (int n : {0, -1, 27453, 27456})
        expectFailure([&]() { descriptor(share("Projects", false, true, n)); });
    expectFailure([]() { inventory(array{share("Projects"), share("projects")}); });
    expectFailure([]() { descriptor(share(LibraryShare, false)); });
    char temporary[] = "/tmp/nanabox-plan9-tests-XXXXXX";
    if (!mkdtemp(temporary))
        sysfail("mkdtemp");
    const fs::path root(temporary);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            fs::remove_all(path);
        }
    } cleanup{root};
    MountTable mounts;
    unsigned calls = 0;
    uint64_t nextId = 1;
    bool busy = false, failFirst = false, gpu = false;
    Platform mock;
    mock.libraryUnion = [&](const std::vector<fs::path> &lower, const fs::path &target,
                            const std::function<void(uint64_t)> &beforePublish) {
        const auto id = nextId++;
        auto row = fakeMount(id, "overlay", "overlay", true);
        row.root = "/";
        row.superOptions = "lowerdir=";
        for (const auto &path : lower)
        {
            if (row.superOptions.back() != '=') row.superOptions += ':';
            row.superOptions += path.string();
        }
        beforePublish(id);
        mounts[target.string()] = {row};
    };
    mock.mounts = [&]() { return mounts; };
    mock.mount = [&](const object &item, const fs::path &target) {
        ++calls;
        if (failFirst && str(item, "Name") == "Projects")
            fail("server unavailable");
        mounts[target.string()] = {fakeMount(nextId++, "9p", source(item), item.at("ReadOnly").as_bool())};
    };
    mock.unmount = [&](const fs::path &target) {
        if (busy)
            fail("busy");
        mounts.erase(target.string());
    };
    mock.prepare = [](const fs::path &) { return false; };
    mock.gpu = [&](bool active) { gpu = active; };
    Manager mgr(root / "state", root / "media", root / "wsl", mock);
    auto projects = share("Projects");
    auto library = share(LibraryShare, true);
    auto drivers = share(DriverShare, true);
    auto desired = inventory(array{projects, library, drivers, share("Manual", true, false)});
    assert(
        dispatch(mgr, request("Update", {{"Shares", array{projects, library, drivers, share("Manual", true, false)}}}))
            .at("Success")
            .as_bool());
    mgr.reconcile(128);
    assert(calls == 3 && gpu && mounts.count((root / "media/Projects").string()) &&
           mounts.count((root / "wsl/drivers").string()) && mounts.count((root / "wsl/lib").string()));
    // Share lookup preserves the host's exact spelling even though inventory
    // duplicate detection is case-insensitive.
    expectFailure([&]() { mgr.manualMount("projects"); });
    mgr.reconcile(128);
    assert(calls == 3);
    mgr.manualUnmount("Projects");
    mgr.reconcile(128);
    assert(calls == 3);
    mgr.update(desired);
    mgr.reconcile(128);
    assert(calls == 3);
    mgr.manualMount("Projects", (root / "custom").string());
    assert(mounts.count((root / "custom").string()));
    mgr.manualMount("Manual");
    assert(mounts.at((root / "media/Manual").string())[0].ro);
    busy = true;
    expectFailure([&]() { mgr.prepareRemove("Projects", 50001); });
    assert(mounts.count((root / "custom").string()));
    busy = false;
    expectFailure([&]() { mgr.prepareRemove("Projects", 50002); });
    mgr.prepareRemove("Projects", 50001);
    assert(!mounts.count((root / "custom").string()));
    mgr.update({});
    mgr.reconcile(128);
    assert(mounts.empty() && !gpu);
    // Explicit local mounts survive host inventory refresh and service restart.
    const auto localTarget = (root / "local").string();
    mgr.manualMount("Local", localTarget, 50002, true);
    mgr.update(desired);
    mgr.reconcile(128);
    assert(mounts.at(localTarget)[0].ro);
    Manager localRestart(root / "state", root / "media", root / "wsl", mock);
    localRestart.update({});
    localRestart.reconcile(128);
    assert(mounts.size() == 1 && mounts.count(localTarget));
    expectFailure([&]() { localRestart.manualMount("local", (root / "other").string(), 50002); });
    expectFailure([&]() { localRestart.manualMount("nanabox.hostdrivers", (root / "other").string(), 50002); });
    // A host definition takes ownership and cannot be shadowed by a local mount.
    localRestart.update(inventory(array{share("Local", true, false, 50003)}));
    localRestart.reconcile(128);
    assert(!mounts.count(localTarget));
    localRestart.manualMount("Local", localTarget);
    assert(mounts.at(localTarget)[0].source == source(share("Local", true, false, 50003)));
    localRestart.update({});
    localRestart.reconcile(128);
    assert(mounts.empty());
    localRestart.manualMount("Local", localTarget, 50002);
    localRestart.manualUnmount("Local");
    assert(mounts.empty() && localRestart.query().at("Shares").as_array().empty());
    // Foreign filesystems must be left intact, and unavailable shares must retry without starving others.
    auto target = (root / "media/Projects").string();
    mounts[target] = {fakeMount(nextId++, "tmpfs", "tmpfs", false)};
    mgr.update(inventory(array{projects}));
    mgr.reconcile(128);
    assert(mounts.at(target)[0].type == "tmpfs");
    assert(mgr.query().at("Shares").as_array()[0].as_object().contains("Error"));
    mounts.clear();
    mgr.update({});
    mgr.reconcile();
    mgr.update(inventory(array{projects, share("Second")}));
    failFirst = true;
    mgr.reconcile();
    mgr.reconcile();
    assert(mounts.count((root / "media/Second").string()));
    failFirst = false;
    Manager restarted(root / "state", root / "media", root / "wsl", mock);
    restarted.reconcile(128);
    assert(mounts.count(target));
    restarted.cleanup();
    assert(mounts.empty() && !gpu);

    // A saved mount ID binds cleanup to the mount that NanaBox created. A
    // replacement mount at the same target must remain untouched on mismatch.
    {
        MountTable identityMounts;
        uint64_t identityId = 41;
        unsigned identityUnmounts = 0;
        Platform identityOps;
        identityOps.gpu = [](bool) {};
        identityOps.mounts = [&]() { return identityMounts; };
        identityOps.mount = [&](const object &item, const fs::path &target) {
            identityMounts[target.string()] = {fakeMount(identityId, "9p", source(item), item.at("ReadOnly").as_bool())};
        };
        identityOps.unmount = [&](const fs::path &target) {
            ++identityUnmounts;
            identityMounts.erase(target.string());
        };
        identityOps.prepare = [](const fs::path &) { return false; };
        Manager identity(root / "identity-state", root / "identity-media", root / "identity-wsl", identityOps);
        auto owned = share("Identity");
        identity.update(inventory(array{owned}));
        identity.reconcile();
        auto identityTarget = (root / "identity-media/Identity").string();
        assert(identityMounts.count(identityTarget));
        identityMounts[identityTarget][0].id++;
        auto status = identity.query().at("Shares").as_array()[0].as_object();
        assert(status.at("Mounted").is_bool() && !status.at("Mounted").as_bool());
        assert(status.contains("Error"));
        identity.reconcile();
        assert(identityMounts.count(identityTarget) && identityUnmounts == 0);
        expectFailure([&]() { identity.prepareRemove("Identity", 50001); });
        assert(identityMounts.count(identityTarget) && identityUnmounts == 0);
        identityMounts[identityTarget][0].id--;
        identity.cleanup();
        assert(identityMounts.empty() && identityUnmounts == 1);
    }

    // A read-only option change replaces the automatic mount with the new
    // access mode; a manual read-only override remains read-only as well.
    {
        MountTable optionMounts;
        uint64_t optionId = 70;
        Platform optionOps;
        optionOps.gpu = [](bool) {};
        optionOps.mounts = [&]() { return optionMounts; };
        optionOps.mount = [&](const object &item, const fs::path &target) {
            optionMounts[target.string()] = {fakeMount(optionId++, "9p", source(item), item.at("ReadOnly").as_bool())};
        };
        optionOps.unmount = [&](const fs::path &target) { optionMounts.erase(target.string()); };
        optionOps.prepare = [](const fs::path &) { return false; };
        Manager options(root / "options-state", root / "options-media", root / "options-wsl", optionOps);
        auto readOnly = share("Options", true);
        options.update(inventory(array{readOnly}));
        options.reconcile();
        auto optionTarget = (root / "options-media/Options").string();
        assert(optionMounts.at(optionTarget)[0].ro);
        auto writable = share("Options", false);
        options.update(inventory(array{writable}));
        options.reconcile();
        assert(optionMounts.at(optionTarget).size() == 1 && !optionMounts.at(optionTarget)[0].ro);
        options.manualUnmount("Options");
        options.manualMount("Options", (root / "options-custom").string(), 0, true);
        assert(optionMounts.at((root / "options-custom").string())[0].ro);
        options.cleanup();
        assert(optionMounts.empty());
    }

    // The manager removes only mount directories it created itself.
    {
        MountTable ownerMounts;
        Platform ownerOps;
        ownerOps.gpu = [](bool) {};
        ownerOps.mounts = [&]() { return ownerMounts; };
        ownerOps.mount = [&](const object &item, const fs::path &target) {
            ownerMounts[target.string()] = {fakeMount(90, "9p", source(item), item.at("ReadOnly").as_bool())};
        };
        ownerOps.unmount = [&](const fs::path &target) { ownerMounts.erase(target.string()); };
        ownerOps.prepare = [](const fs::path &target) { return fs::create_directory(target); };
        Manager owner(root / "owner-state", root / "owner-media", root / "owner-wsl", ownerOps);
        auto owned = share("Owned", false, false);
        auto existing = share("Existing", false, false, 50002);
        owner.update(inventory(array{owned, existing}));
        auto ownedTarget = root / "created-target";
        auto existingTarget = root / "existing-target";
        fs::create_directory(existingTarget);
        expectFailure([&]() { owner.manualMount("Owned", "relative/path"); });
        expectFailure([&]() { owner.manualMount("Owned", (root / ".." / "escape").string()); });
        owner.manualMount("Owned", ownedTarget.string());
        owner.manualMount("Existing", existingTarget.string());
        owner.manualUnmount("Owned");
        owner.manualUnmount("Existing");
        assert(!fs::exists(ownedTarget));
        assert(fs::is_directory(existingTarget));
        owner.cleanup();
    }
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    Fd a(pair[0]), b(pair[1]);
    sendFrame(a, request("Query"));
    auto response = dispatch(restarted, receive(b));
    assert(response.at("Success").as_bool());
    auto bad = dispatch(restarted, request("Update", {{"Shares", array{share("x"), share("X")}}}));
    assert(!bad.at("Success").as_bool());
    auto config = root / "managed.conf";
    bool changed = false;
    managedFile(config, std::string(Marker) + "/test\n", true, changed);
    assert(changed && fs::exists(config));
    changed = false;
    managedFile(config, std::string(Marker) + "/test\n", true, changed);
    assert(!changed);
    managedFile(config, "", false, changed);
    assert(changed && !fs::exists(config));
    atomicWrite(config, "foreign\n", 0644);
    changed = false;
    managedFile(config, "", false, changed);
    assert(!changed && readFile(config) == "foreign\n");
    expectFailure([&]() { managedFile(config, std::string(Marker), true, changed); });
    std::cout << "Plan 9 protocol, mount identity, ownership, path, case, options, GPU paths and managed environment tests passed\n";
}
