// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/base.h>

namespace NanaBox
{
// Namespace is an HCS naming scope, not a Windows security boundary. Use an
// explicit globally unique kernel ID; never derive a VM SID or wire ID by
// concatenating the namespace and friendly display name.
struct HcsNamespaceIdentity
{
    std::string NamespaceId, KernelId;
    bool HasKernelId() const noexcept { return !KernelId.empty(); }
    bool Scoped() const noexcept
    {
        return !NamespaceId.empty();
    }
    static HcsNamespaceIdentity Parse(nlohmann::json const &value)
    {
        if (!value.is_object() || value.size() != 2 || !value.contains("NamespaceId") || !value.contains("KernelId"))
            throw winrt::hresult_invalid_argument(
                L"An explicit HCS identity requires its naming scope and persistent kernel identity.");
        auto scope = value.at("NamespaceId").get<std::string>();
        return {scope.empty() ? std::string{} : CanonicalNativeCheckpointId(scope),
                CanonicalNativeCheckpointId(value.at("KernelId").get<std::string>())};
    }
    void Validate() const
    {
        if (NamespaceId.empty() && KernelId.empty())
            return;
        if ((!NamespaceId.empty() && CanonicalNativeCheckpointId(NamespaceId) != NamespaceId) ||
            CanonicalNativeCheckpointId(KernelId) != KernelId)
            throw winrt::hresult_invalid_argument(
                L"HCS identities require a canonical nonzero kernel GUID and an empty or canonical nonzero namespace GUID.");
    }
    nlohmann::json Describe() const
    {
        Validate();
        if (!HasKernelId())
            return nullptr;
        return {{"NamespaceId", NamespaceId}, {"KernelId", KernelId}};
    }
    static std::string NewKernelId()
    {
        GUID id{};
        winrt::check_hresult(::CoCreateGuid(&id));
        wchar_t text[40]{};
        ::StringFromGUID2(id, text, 40);
        return CanonicalNativeCheckpointId(winrt::to_string(text));
    }
    static HcsNamespaceIdentity Create(std::string const &namespaceId)
    {
        return {CanonicalNativeCheckpointId(namespaceId), NewKernelId()};
    }
    static HcsNamespaceIdentity CreateGlobal() { return {{}, NewKernelId()}; }
    void RegenerateForClone()
    {
        Validate();
        if (HasKernelId())
            KernelId = NewKernelId();
    }
    std::string KernelName(std::string const &legacyName) const
    {
        Validate();
        if (HasKernelId())
            return KernelId;
        if (legacyName.empty() || legacyName.size() > 4096 || legacyName.find('\0') != legacyName.npos)
            throw winrt::hresult_invalid_argument();
        return legacyName;
    }
};
inline bool SameHcsNamespaceIdentity(HcsNamespaceIdentity const &first, HcsNamespaceIdentity const &second)
{
    first.Validate();
    second.Validate();
    return first.NamespaceId == second.NamespaceId && first.KernelId == second.KernelId;
}
} // namespace NanaBox
