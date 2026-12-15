// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef __linux__
#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace NanaBox::LinuxNetworkdIPv4
{
    struct Intent
    {
        std::string Backend, Persistence, Mac, Mode, Address, Gateway;
        unsigned Prefix = 0;
        std::vector<std::string> Dns;
    };
    struct Plan { std::string Mac, Filename, Contents; };
    inline std::string Marker(std::string_view mac)
    { return "# HCSBox Guest Tool managed IPv4; version=1; mac=" + std::string(mac) + "\n"; }
    inline std::uint32_t Unicast(std::string const& value)
    {
        in_addr ip{};
        if (value.find('\0') != std::string::npos || inet_pton(AF_INET, value.c_str(), &ip) != 1)
            throw std::invalid_argument("Expected a literal IPv4 address");
        auto n = ntohl(ip.s_addr);
        auto first = n >> 24;
        if (!first || first == 127 || first >= 224 || (n & 0xffff0000u) == 0xa9fe0000u)
            throw std::invalid_argument("Expected a non-link-local IPv4 unicast address");
        return n;
    }
    inline std::string ManagedFilename(std::string_view mac)
    {
        if (mac.size() != 12 || mac.find_first_not_of("0123456789abcdef") != std::string_view::npos ||
            mac == "000000000000" || std::string_view("13579bdf").find(mac[1]) != std::string_view::npos)
            throw std::invalid_argument("Expected one normalized unicast MAC");
        return "05-hcsbox-ipv4-" + std::string(mac) + ".network";
    }
    inline Plan Build(Intent const& i)
    {
        if (i.Backend != "SystemdNetworkd" || i.Persistence != "Persistent")
            throw std::invalid_argument("Explicit SystemdNetworkd Persistent intent is required");
        auto name = ManagedFilename(i.Mac);
        std::string mac;
        for (std::size_t pos = 0; pos < i.Mac.size(); pos += 2)
        {
            if (pos) mac += ':';
            mac += i.Mac.substr(pos, 2);
        }
        Plan plan{i.Mac, name,
            Marker(i.Mac) + "[Match]\nMACAddress=" + mac + "\n\n[Network]\n"};
        if (i.Mode == "Dhcp")
        {
            if (i.Prefix || !i.Address.empty() || !i.Gateway.empty() || !i.Dns.empty())
                throw std::invalid_argument("DHCP intent must not include static settings");
            plan.Contents += "DHCP=ipv4\n";
        }
        else if (i.Mode == "Static")
        {
            if (i.Prefix < 1 || i.Prefix > 32 || i.Dns.size() > 16)
                throw std::invalid_argument("Invalid IPv4 prefix or DNS list length");
            auto address = Unicast(i.Address);
            auto mask = UINT32_MAX << (32 - i.Prefix);
            auto usable = [&](std::uint32_t ip) {
                auto host = ip & ~mask;
                return i.Prefix >= 31 || (host != 0 && host != ~mask);
            };
            if (!usable(address)) throw std::invalid_argument("Static address is subnet or broadcast");
            plan.Contents += "DHCP=no\nAddress=" + i.Address + "/" + std::to_string(i.Prefix) + "\n";
            if (!i.Gateway.empty())
            {
                auto gateway = Unicast(i.Gateway);
                if (i.Prefix == 32 || gateway == address || !usable(gateway) || (gateway & mask) != (address & mask))
                    throw std::invalid_argument("Gateway must be a different unicast in the selected subnet");
                plan.Contents += "Gateway=" + i.Gateway + "\n";
            }
            std::vector<std::uint32_t> seen;
            for (auto const& dns : i.Dns)
            {
                auto parsed = Unicast(dns);
                for (auto known : seen) if (known == parsed) throw std::invalid_argument("Duplicate DNS server");
                seen.push_back(parsed);
                plan.Contents += "DNS=" + dns + "\n";
            }
        }
        else throw std::invalid_argument("Unsupported persistent IPv4 mode");
        return plan;
    }

    [[noreturn]] inline void Sys(char const* message)
    { throw std::system_error(errno, std::generic_category(), message); }
    struct Fd
    {
        int Value;
        explicit Fd(int value) : Value(value) {}
        ~Fd() { if (Value >= 0) close(Value); }
        Fd(Fd const&) = delete;
        Fd& operator=(Fd const&) = delete;
    };
    inline void Sync(int fd)
    { while (fsync(fd) != 0) if (errno != EINTR) Sys("sync networkd configuration"); }

    // fd must be an already-authenticated directory, not a path from RPC.
    // This function never opens a caller-provided filename.
    inline std::optional<std::string> Read(int dir, Plan const& plan, bool inactiveDraft=false)
    {
        if (plan.Filename != ManagedFilename(plan.Mac)+(inactiveDraft?".draft":"")) throw std::invalid_argument("Invalid managed networkd basename");
        Fd file(openat(dir, plan.Filename.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
        if (file.Value < 0)
        {
            if (errno == ENOENT) return std::nullopt;
            Sys("open owned networkd configuration");
        }
        struct stat st{};
        if (fstat(file.Value, &st) != 0) Sys("stat networkd configuration");
        if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0022) || st.st_nlink != 1 || st.st_size > 16384)
            throw std::runtime_error("Refusing unsafe or externally writable networkd configuration");
        std::string contents;
        char data[4096];
        for (;;)
        {
            auto size = read(file.Value, data, sizeof(data));
            if (size < 0) { if (errno == EINTR) continue; Sys("read networkd configuration"); }
            if (!size) break;
            contents.append(data, static_cast<std::size_t>(size));
            if (contents.size() > 16384) throw std::runtime_error("Networkd configuration is too large");
        }
        auto marker = Marker(plan.Mac);
        if (contents.compare(0, marker.size(), marker) != 0)
            throw std::runtime_error("Refusing to overwrite a file not owned by HCSBox");
        return contents;
    }

    inline void Publish(int dir, Plan const& plan, std::string const& contents, bool replace, bool inactiveDraft=false, Fd* publishedPin=nullptr)
    {
        auto marker = Marker(plan.Mac);
        if (plan.Filename != ManagedFilename(plan.Mac)+(inactiveDraft?".draft":"") || contents.compare(0, marker.size(), marker) != 0)
            throw std::invalid_argument("Invalid managed networkd basename or ownership marker");
        if(publishedPin&&publishedPin->Value!=-1)throw std::invalid_argument("Publication pin must be empty");
        if(inactiveDraft&&replace)throw std::invalid_argument("Inactive drafts cannot replace existing files");
        static std::atomic<unsigned> sequence{};
        std::string temporary;
        int raw = -1;
        for (unsigned i = 0; i < 16; ++i)
        {
            temporary = ".hcsbox-networkd-" + std::to_string(getpid()) + "-" + std::to_string(sequence++);
            raw = openat(dir, temporary.c_str(), (publishedPin?O_RDWR:O_WRONLY) | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
            if (raw >= 0 || errno != EEXIST) break;
        }
        if (raw < 0) Sys("create networkd staging file");
        Fd file(raw);
        struct Cleanup
        {
            int Dir;
            std::string const& Name;
            bool Enabled;
            ~Cleanup() { if(Enabled)unlinkat(Dir, Name.c_str(), 0); }
        } cleanup{dir, temporary, !publishedPin};
        if (fchmod(file.Value, 0644) != 0) Sys("set managed networkd file mode");
        std::size_t n = 0;
        while (n < contents.size())
        {
            auto count = write(file.Value, contents.data() + n, contents.size() - n);
            if (count < 0) { if (errno == EINTR) continue; Sys("write networkd staging file"); }
            if (!count) throw std::runtime_error("Incomplete networkd staging write");
            n += static_cast<std::size_t>(count);
        }
        Sync(file.Value);
        if (replace)
        {
            if (renameat(dir, temporary.c_str(), dir, plan.Filename.c_str()) != 0) Sys("replace owned networkd configuration");
        }
        else
        {
            // Fail closed if the filesystem cannot atomically refuse replacement.
            if (syscall(SYS_renameat2, dir, temporary.c_str(), dir, plan.Filename.c_str(), RENAME_NOREPLACE) != 0)
                Sys("publish new networkd configuration without replacement");
        }
        cleanup.Enabled=false; // The renamed temporary basename is no longer ours.
        if(publishedPin)
        {
            publishedPin->Value=file.Value;
            file.Value=-1;
        }
    }

    // Preflight must prove the requested adapter is dedicated, identity/revision
    // are unchanged, and managed by networkd with no effective foreign profile
    // (including IPv6 options). Verify must reload/apply only the selected
    // adapter and confirm the effective file plus runtime state. No default hooks.
    // It receives std::nullopt for rollback to the prior absent managed file.
    template<class Preflight, class Verify>
    void Apply(int trustedDirectory, Intent const& intent, Preflight preflight, Verify verify)
    {
        auto plan = Build(intent);
        Fd dir(openat(trustedDirectory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (dir.Value < 0) Sys("open authenticated networkd directory");
        struct stat st{};
        if (fstat(dir.Value, &st) != 0) Sys("stat networkd directory");
        if (st.st_uid != geteuid() || (st.st_mode & 0022))
            throw std::runtime_error("Networkd configuration directory is not protected");
        while (flock(dir.Value, LOCK_EX | LOCK_NB) != 0) if (errno != EINTR) Sys("lock networkd configuration directory");
        auto previous = Read(dir.Value, plan);
        if (!preflight(plan, previous))
            throw std::runtime_error("Networkd ownership and effective profile must be verified before persistent IPv4 changes");
        if (Read(dir.Value, plan) != previous)
            throw std::runtime_error("Managed networkd file changed during preflight");
        auto desired = std::optional<std::string>(plan.Contents);
        bool published = false;
        try
        {
            if (previous != desired)
            {
                Publish(dir.Value, plan, *desired, previous.has_value());
                published = true;
                Sync(dir.Value);
            }
            if (Read(dir.Value, plan) != desired || !verify(plan, desired) || Read(dir.Value, plan) != desired)
                throw std::runtime_error("Persistent IPv4 file or effective manager readback did not match");
        }
        catch (...)
        {
            if (published)
            {
                try
                {
                    if (Read(dir.Value, plan) != desired)
                        throw std::runtime_error("Managed file changed during the transaction; refusing to overwrite it");
                    if (previous) Publish(dir.Value, plan, *previous, true);
                    else if (unlinkat(dir.Value, plan.Filename.c_str(), 0) != 0) Sys("remove new managed networkd file");
                    Sync(dir.Value);
                    if (Read(dir.Value, plan) != previous || !verify(plan, previous) || Read(dir.Value, plan) != previous)
                        throw std::runtime_error("Previous effective state was not confirmed");
                }
                catch (...) { throw std::runtime_error("Persistent IPv4 failed and rollback could not be verified; inspect the guest before retrying"); }
            }
            throw;
        }
    }
}
#endif
