// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included inside LinuxPackageStore. Projection never writes /usr/lib/wsl/lib.
    static std::string ProjectionPath(File const &file)
    {
        if (file.Role != "LinuxDriver" || file.Name.rfind("linux/drivers/", 0) != 0)
            return {};
        auto path = file.Name.substr(14);
        if (!LinuxEnvironmentPath(path) || path.find('/') == path.npos)
            throw std::runtime_error("DriverStore projection requires a package directory and filename");
        return path;
    }
    static Fd ProjectionRoot(bool create)
    {
        // Pin every ancestor; aliases such as /lib -> /usr/lib are resolved by
        // OpenDirectory once and each physical ancestor must be protected.
        auto base = OpenDirectory("/usr/lib");
        auto wsl = Child(base.Value, "wsl", create);
        return Child(wsl.Value, "drivers", create);
    }
    static Json ProjectionIdentity(struct stat const &value)
    {
        return {{"Device", value.st_dev}, {"Inode", value.st_ino}};
    }
    static bool ProjectionIdentityMatches(Json const &value, struct stat const &actual)
    {
        return value.at("Device").get<std::uint64_t>() == static_cast<std::uint64_t>(actual.st_dev) &&
               value.at("Inode").get<std::uint64_t>() == static_cast<std::uint64_t>(actual.st_ino);
    }
    static bool ProjectionLink(int parent, std::string const &name, Json const &entry)
    {
        struct stat value{};
        if (::fstatat(parent, name.c_str(), &value, AT_SYMLINK_NOFOLLOW))
        {
            if (errno == ENOENT)
                return false;
            Fail("Cannot inspect GPU projection identity");
        }
        if (!S_ISLNK(value.st_mode) || value.st_uid || !ProjectionIdentityMatches(entry.at("Link"), value))
            throw std::runtime_error("GPU projection identity changed; preserve the entry and recover explicitly");
        char target[4096];
        auto count = ::readlinkat(parent, name.c_str(), target, sizeof(target));
        if (count < 0 || static_cast<std::size_t>(count) == sizeof(target) ||
            std::string(target, static_cast<std::size_t>(count)) != entry.at("Target").get<std::string>())
            throw std::runtime_error("GPU projection target changed; preserve the entry");
        return true;
    }
    static void ProjectionParent(int parent, Json const &entry)
    {
        if (!ProjectionIdentityMatches(entry.at("Parent"), Protected(parent, true)))
            throw std::runtime_error("GPU DriverStore parent changed; preserve all files");
    }
    // The receipt is also the publication journal. Each link's identity is
    // durable before its no-replace publication, including crash recovery.
    friend struct LinuxProjectionTestAccess;
    // Only the friend fixture can construct a store over isolated descriptors;
    // production entry points retain fixed paths and ownership/install locks.
    LinuxPackageStore(Fd directory, Fd packages) : Directory(std::move(directory)), Packages(std::move(packages))
    {
        (void)Protected(Directory.Value, true);
        (void)Protected(Packages.Value, true);
    }
    void Project(std::string const &id)
    {
        auto package = Child(Packages.Value, id);
        auto manifest = ReadManifest(package.Value);
        bool any = false;
        for (auto const &file : manifest.Files)
            any = !ProjectionPath(file).empty() || any;
        if (any)
        {
            auto root = ProjectionRoot(true);
            ProjectAt(id, root.Value);
        }
    }
    // Private descriptor seam for isolated filesystem fixtures. Production
    // callers can only obtain the fixed protected DriverStore root above.
    void ProjectAt(std::string const &id, int projectionRoot)
    {
        auto package = Child(Packages.Value, id);
        auto manifest = ReadManifest(package.Value);
        if (manifest.Id != id)
            throw std::runtime_error("GPU projection package identity changed");
        bool any = false;
        for (auto const &file : manifest.Files)
            any = !ProjectionPath(file).empty() || any;
        if (!any)
            return;
        Fd root(::fcntl(projectionRoot, F_DUPFD_CLOEXEC, 3));
        if (root.Value < 0)
            Fail("Cannot pin GPU projection root");
        (void)Protected(root.Value, true);
        Json receipt = {{"Version", 1}, {"PackageId", id}, {"Entries", Json::array()}};
        if (Exists(package.Value, "projection.json"))
            receipt = Json::parse(Read(package.Value, "projection.json"));
        if (receipt.at("Version") != 1 || receipt.at("PackageId") != id || !receipt.at("Entries").is_array() ||
            receipt.at("Entries").size() > manifest.Files.size() || receipt.value("Retiring", false))
            throw std::runtime_error("Invalid retained GPU projection receipt");
        std::set<std::string> seen;
        for (auto const &entry : receipt.at("Entries"))
        {
            auto path = entry.at("Path").get<std::string>();
            if (!Relative(path) || !seen.insert(path).second)
                throw std::runtime_error("Invalid GPU projection receipt path");
            bool authenticated = false;
            for (auto const &file : manifest.Files)
                if (ProjectionPath(file) == path && entry.at("SHA256") == file.Sha256 &&
                    entry.at("Target") == std::string(Root) + "/packages/" + id + "/" + file.Name)
                    authenticated = true;
            if (!authenticated)
                throw std::runtime_error("Projection receipt does not match its authenticated manifest");
        }
        for (auto const &file : manifest.Files)
        {
            auto path = ProjectionPath(file);
            if (path.empty())
                continue;
            Transfer(package.Value, -1, file, false);
            auto parent = RelativeParent(root.Value, path, true);
            auto name = path.substr(path.find_last_of('/') + 1);
            Json *retained = nullptr;
            for (auto &entry : receipt.at("Entries"))
                if (entry.at("Path") == path)
                    retained = &entry;
            if (retained)
            {
                auto &entry = *retained;
                ProjectionParent(parent.Value, entry);
                auto temporary = entry.at("Temporary").get<std::string>();
                if (!Component(temporary) || temporary.rfind(".nanabox-gpu-", 0) != 0)
                    throw std::runtime_error("Invalid GPU projection staging name");
                if (!ProjectionLink(parent.Value, name, entry))
                {
                    if (!ProjectionLink(parent.Value, temporary, entry))
                        throw std::runtime_error("GPU projection and its staged identity are missing");
                    if (::linkat(parent.Value, temporary.c_str(), parent.Value, name.c_str(), 0))
                        Fail("Cannot publish retained GPU projection without replacement");
                }
                if (ProjectionLink(parent.Value, temporary, entry) && ::unlinkat(parent.Value, temporary.c_str(), 0))
                    Fail("Cannot retire GPU projection staging link");
                if (::fsync(parent.Value))
                    Fail("Cannot flush GPU DriverStore projection");
                continue;
            }
            if (Exists(parent.Value, name.c_str()))
            {
                // Existing regular files may satisfy the contract, but remain
                // foreign and are never recorded as owned or later removed.
                auto existing = file;
                existing.Name = path;
                Transfer(root.Value, -1, existing, false);
                continue;
            }
            auto target = std::string(Root) + "/packages/" + id + "/" + file.Name;
            auto temporary = ".nanabox-gpu-" + Nonce();
            if (::symlinkat(target.c_str(), parent.Value, temporary.c_str()))
                Fail("Cannot stage GPU DriverStore projection");
            struct stat link{};
            if (::fstatat(parent.Value, temporary.c_str(), &link, AT_SYMLINK_NOFOLLOW) || ::fsync(parent.Value))
                Fail("Cannot pin staged GPU projection");
            receipt["Entries"].push_back({{"Path", path}, {"Target", target}, {"SHA256", file.Sha256},
                                          {"Parent", ProjectionIdentity(Protected(parent.Value, true))},
                                          {"Link", ProjectionIdentity(link)}, {"Temporary", temporary}});
            Atomic(package.Value, "projection.json", receipt.dump() + "\n");
            if (::linkat(parent.Value, temporary.c_str(), parent.Value, name.c_str(), 0))
                Fail("Cannot publish GPU projection; existing files are preserved");
            if (::unlinkat(parent.Value, temporary.c_str(), 0) || ::fsync(parent.Value))
                Fail("Cannot flush GPU projection publication");
        }
    }
    // Called only after the maintenance reference census and approval gates.
    // An interrupted retirement resumes from the same exact receipt; missing
    // recorded links are accepted only after the retirement intent is durable.
    void RetireProjection(std::string const &id)
    {
        auto root = ProjectionRoot(false);
        RetireProjectionAt(id, root.Value);
    }
    void RetireProjectionAt(std::string const &id, int projectionRoot)
    {
        if (id == Active() || Exists(Directory.Value, "journal.json"))
            throw std::runtime_error("Deactivate and resolve the GPU transaction before retiring projection");
        auto package = Child(Packages.Value, id);
        if (!Exists(package.Value, "projection.json"))
            return;
        auto manifest = ReadManifest(package.Value);
        auto receipt = Json::parse(Read(package.Value, "projection.json"));
        if (manifest.Id != id || receipt.at("Version") != 1 || receipt.at("PackageId") != id ||
            !receipt.at("Entries").is_array() || receipt.at("Entries").size() > manifest.Files.size())
            throw std::runtime_error("Invalid GPU projection retirement receipt");
        Fd root(::fcntl(projectionRoot, F_DUPFD_CLOEXEC, 3));
        if (root.Value < 0)
            Fail("Cannot pin GPU projection retirement root");
        (void)Protected(root.Value, true);
        std::set<std::string> seen;
        // Validate all identities before deleting any entry. Foreign/matching
        // files never appear in this receipt and are never touched.
        for (auto const &entry : receipt.at("Entries"))
        {
            auto path = entry.at("Path").get<std::string>();
            bool authenticated = false;
            for (auto const &file : manifest.Files)
                if (ProjectionPath(file) == path && entry.at("SHA256") == file.Sha256 &&
                    entry.at("Target") == std::string(Root) + "/packages/" + id + "/" + file.Name)
                {
                    Transfer(package.Value, -1, file, false);
                    authenticated = true;
                }
            auto temporary = entry.at("Temporary").get<std::string>();
            if (!authenticated || !seen.insert(path).second || !Component(temporary) ||
                temporary.rfind(".nanabox-gpu-", 0) != 0)
                throw std::runtime_error("Projection retirement does not match its authenticated package");
            auto parent = RelativeParent(root.Value, path, false);
            ProjectionParent(parent.Value, entry);
            auto present = ProjectionLink(parent.Value, path.substr(path.find_last_of('/') + 1), entry);
            auto staged = ProjectionLink(parent.Value, temporary, entry);
            if (!receipt.value("Retiring", false) && !present && !staged)
                throw std::runtime_error("GPU projection identity disappeared before retirement");
        }
        receipt["Retiring"] = true;
        Atomic(package.Value, "projection.json", receipt.dump() + "\n");
        for (auto const &entry : receipt.at("Entries"))
        {
            auto path = entry.at("Path").get<std::string>();
            auto parent = RelativeParent(root.Value, path, false);
            ProjectionParent(parent.Value, entry);
            for (auto const &name : {path.substr(path.find_last_of('/') + 1), entry.at("Temporary").get<std::string>()})
                if (ProjectionLink(parent.Value, name, entry) && ::unlinkat(parent.Value, name.c_str(), 0))
                    Fail("Cannot retire exact owned GPU projection");
            if (::fsync(parent.Value))
                Fail("Cannot flush GPU projection retirement");
        }
        if (::unlinkat(package.Value, "projection.json", 0) || ::fsync(package.Value))
            Fail("Cannot commit GPU projection retirement");
        Atomic(Directory.Value, "control-revision", Nonce() + "\n", 0600);
    }
