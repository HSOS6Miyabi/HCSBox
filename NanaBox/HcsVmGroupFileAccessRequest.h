// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// Pure request validation. This header deliberately has no Windows headers,
// filesystem queries, token/ACL operations, store access or native backend.
namespace NanaBox::HcsVmGroupFiles
{
using Json = nlohmann::json;
constexpr char Scope[] = "HostVirtualMachineGroup";
constexpr char GroupSid[] = "S-1-5-83-0";
enum class Action { Capabilities, Journal, CreateFile, Inspect, Grant, Revoke };
struct Request
{
    Action Operation = Action::Capabilities;
    std::string ActionName, OwnerSid, Id, RequestId, SourceFilePath, ExpectedFileIdentity;
    std::uint64_t ExpectedRevision = 0;
    bool Confirmed = false;
    Json ExpectedAclFingerprint;
};
[[noreturn]] inline void Invalid(char const* reason) { throw std::invalid_argument(reason); }
inline std::uint64_t Number(Json const& value)
{
    if (!value.is_number_unsigned() && !(value.is_number_integer() && value.get<std::int64_t>() >= 0))
        Invalid("A nonnegative integer is required.");
    return value.get<std::uint64_t>();
}
inline std::string Text(Json const& value, size_t maximum)
{
    if (!value.is_string()) Invalid("A string is required.");
    auto result = value.get<std::string>();
    if (result.empty() || result.size() > maximum || result.find('\0') != result.npos) Invalid("Invalid bounded string.");
    return result;
}
inline std::uint64_t Decimal(std::string const& text, std::uint64_t maximum)
{
    if (text.empty() || (text.size() > 1 && text[0] == '0')) Invalid("Noncanonical decimal identity.");
    std::uint64_t result = 0;
    for (char c : text)
    {
        if (c < '0' || c > '9' || result > (maximum - static_cast<unsigned>(c - '0')) / 10)
            Invalid("Decimal identity out of range.");
        result = result * 10 + static_cast<unsigned>(c - '0');
    }
    return result;
}
inline void SidSyntax(std::string const& sid)
{
    if (sid.size() < 7 || sid.size() > 184 || sid.rfind("S-1-", 0) != 0) Invalid("A canonical revision-one SID is required.");
    size_t position = 4, count = 0;
    for (;;)
    {
        auto end = sid.find('-', position);
        Decimal(sid.substr(position, end == sid.npos ? end : end - position), count ? UINT32_MAX : 0xffffffffffffull);
        ++count;
        if (end == sid.npos) break;
        position = end + 1;
    }
    if (count < 2 || count > 16) Invalid("Invalid SID subauthority count.");
}
inline std::string Guid(Json const& value)
{
    auto result = Text(value, 38);
    if (result.size() == 38 && result.front() == '{' && result.back() == '}') result = result.substr(1, 36);
    if (result.size() != 36) Invalid("A nonzero UUID is required.");
    bool nonzero = false;
    for (size_t i = 0; i < result.size(); ++i)
    {
        auto& c = result[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') Invalid("Invalid UUID separator."); continue; }
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c + 'a' - 'A');
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) Invalid("Invalid UUID digit.");
        if (c != '0') nonzero = true;
    }
    if (!nonzero) Invalid("A nonzero UUID is required.");
    return result;
}
inline void LocalPathSyntax(std::string const& path)
{
    if (path.size() < 4 || path.size() > 4096 ||
        !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) || path[1] != ':' || path[2] != '\\')
        Invalid("A drive-rooted local absolute file path is required.");
    size_t position = 3;
    while (position < path.size())
    {
        auto end = path.find('\\', position); auto component = path.substr(position, end == path.npos ? end : end - position);
        if (component.empty() || component == "." || component == ".." || component.back() == '.' || component.back() == ' ')
            Invalid("Noncanonical path component.");
        for (unsigned char c : component) if (c < 32 || std::string("/:\"<>|?*").find(static_cast<char>(c)) != std::string::npos)
            Invalid("Unsupported path syntax or stream.");
        auto stem = component.substr(0, component.find('.'));
        for (auto& c : stem) if (c >= 'a' && c <= 'z') c = static_cast<char>(c + 'A' - 'a');
        auto port = stem.size() >= 4 && (stem.substr(0, 3) == "COM" || stem.substr(0, 3) == "LPT");
        auto suffix = port ? stem.substr(3) : std::string();
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$" ||
            (port && ((suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9') ||
                suffix == "\xc2\xb9" || suffix == "\xc2\xb2" || suffix == "\xc2\xb3")))
            Invalid("Device paths are not accepted.");
        if (end == path.npos) return;
        position = end + 1;
    }
    Invalid("A file path cannot end in a separator.");
}
inline void FileIdentitySyntax(std::string const& identity)
{
    auto colon = identity.find(':');
    if (colon == identity.npos || identity.size() - colon - 1 != 32) Invalid("A volume/file ID witness is required.");
    Decimal(identity.substr(0, colon), UINT64_MAX);
    for (size_t i = colon + 1; i < identity.size(); ++i)
        if (!((identity[i] >= '0' && identity[i] <= '9') || (identity[i] >= 'a' && identity[i] <= 'f')))
            Invalid("File ID must contain canonical hexadecimal digits.");
}
inline std::vector<unsigned char> Bytes(std::string const& text)
{
    if (text.empty() || text.size() > 16384 || text.size() % 2) Invalid("Invalid bounded ACE byte fingerprint.");
    std::vector<unsigned char> result;
    auto digit = [](char c) -> unsigned
    {
        if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
        Invalid("ACE fingerprints require lowercase hexadecimal.");
    };
    for (size_t i = 0; i < text.size(); i += 2) result.push_back(static_cast<unsigned char>((digit(text[i]) << 4) | digit(text[i + 1])));
    return result;
}
inline void AclSyntax(Json const& acl)
{
    if (!acl.is_object() || acl.size() != 5 || !acl.contains("Owner") || !acl.contains("Group") ||
        !acl.contains("Control") || !acl.contains("AclRevision") || !acl.contains("Aces")) Invalid("Invalid ACL fingerprint fields.");
    auto owner = Text(acl.at("Owner"), 184); SidSyntax(owner);
    if (owner != "S-1-5-18" && owner != "S-1-5-32-544") Invalid("The file owner must be SYSTEM or Administrators.");
    if (!acl.at("Group").is_string()) Invalid("Invalid ACL primary group.");
    auto group = acl.at("Group").get<std::string>(); if (!group.empty()) SidSyntax(group);
    auto control = Number(acl.at("Control")), revision = Number(acl.at("AclRevision"));
    if (control > 65535 || !(control & 0x1000) || !(control & 4) || (revision != 2 && revision != 4) ||
        !acl.at("Aces").is_array() || acl.at("Aces").size() > 64) Invalid("Unprotected or unsupported ACL fingerprint.");
    size_t total = 8;
    for (auto const& ace : acl.at("Aces"))
    {
        if (!ace.is_object() || ace.size() != 5 || !ace.contains("Type") || !ace.contains("Flags") ||
            !ace.contains("Mask") || !ace.contains("Sid") || !ace.contains("Bytes")) Invalid("Invalid ACE fields.");
        auto type = Number(ace.at("Type")), flags = Number(ace.at("Flags")), mask = Number(ace.at("Mask"));
        auto sid = Text(ace.at("Sid"), 184); SidSyntax(sid);
        if (type > 1 || flags > 255 || mask > UINT32_MAX) Invalid("Unsupported ACE values.");
        auto bytes = Bytes(Text(ace.at("Bytes"), 16384)); total += bytes.size();
        if (bytes.size() < 16 || bytes.size() % 4 || total > 8192 || bytes[0] != type || bytes[1] != flags ||
            bytes[2] + 256u * bytes[3] != bytes.size()) Invalid("ACE byte layout disagrees with its fields.");
        auto little = [&](size_t i) -> std::uint32_t
        { return bytes[i] | (static_cast<std::uint32_t>(bytes[i + 1]) << 8) | (static_cast<std::uint32_t>(bytes[i + 2]) << 16) | (static_cast<std::uint32_t>(bytes[i + 3]) << 24); };
        if (little(4) != mask || bytes[8] != 1 || bytes[9] > 15 || 16u + 4u * bytes[9] > bytes.size())
            Invalid("Invalid ACE SID or access mask.");
        std::uint64_t authority = 0; for (size_t i = 10; i < 16; ++i) authority = (authority << 8) | bytes[i];
        auto observed = std::string("S-1-") + std::to_string(authority);
        for (size_t i = 0; i < bytes[9]; ++i) observed += "-" + std::to_string(little(16 + 4 * i));
        if (observed != sid) Invalid("ACE SID fingerprint disagrees with its bytes.");
    }
}
inline Request Parse(Json const& value)
{
    if (!value.is_object() || value.dump().size() > 8192 || Number(value.at("Version")) != 1) Invalid("Invalid VM group file-access request.");
    Request result; result.ActionName = Text(value.at("Action"), 64);
    std::set<std::string> fields{"Version", "Action"};
    auto const& action = result.ActionName;
    if (action == "HcsVmGroupFileAccessCapabilities") result.Operation = Action::Capabilities;
    else
    {
        fields.insert({"OwnerSid", "Scope"});
        result.OwnerSid = Text(value.at("OwnerSid"), 184); SidSyntax(result.OwnerSid);
        if (value.at("Scope") != Scope) Invalid("Explicit HostVirtualMachineGroup scope is required.");
        if (action == "HcsVmGroupFileAccessJournal") result.Operation = Action::Journal;
        else
        {
            bool create = action == "HcsVmGroupFileAccessCreateFile", inspect = action == "HcsVmGroupFileAccessInspect";
            if (create) result.Operation = Action::CreateFile;
            else if (inspect) result.Operation = Action::Inspect;
            else if (action == "HcsGrantVmGroupAccess") result.Operation = Action::Grant;
            else if (action == "HcsRevokeVmGroupAccess") result.Operation = Action::Revoke;
            else Invalid("Unknown VM group file-access action.");
            if (!create) { fields.insert("Id"); result.Id = Guid(value.at("Id")); }
            if (!inspect)
            {
                fields.insert({"RequestId", "ExpectedRevision", "Confirmed"});
                result.RequestId = Guid(value.at("RequestId")); result.ExpectedRevision = Number(value.at("ExpectedRevision"));
                if (result.ExpectedRevision > UINT64_MAX - 2) Invalid("No ledger revision capacity remains.");
                if (!value.at("Confirmed").is_boolean() || !value.at("Confirmed").get<bool>()) Invalid("Explicit confirmed host-wide group access is required.");
                result.Confirmed = true;
                if (create)
                {
                    fields.insert("SourceFilePath"); result.SourceFilePath = Text(value.at("SourceFilePath"), 4096);
                    LocalPathSyntax(result.SourceFilePath);
                }
                else
                {
                    fields.insert({"ExpectedFileIdentity", "ExpectedAclFingerprint"});
                    result.ExpectedFileIdentity = Text(value.at("ExpectedFileIdentity"), 53); FileIdentitySyntax(result.ExpectedFileIdentity);
                    result.ExpectedAclFingerprint = value.at("ExpectedAclFingerprint"); AclSyntax(result.ExpectedAclFingerprint);
                }
            }
        }
    }
    for (auto const& [key, field] : value.items()) if (!fields.count(key)) Invalid("Unexpected VM group file-access request field.");
    return result;
}
}
