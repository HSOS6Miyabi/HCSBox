#pragma once
#include <string_view>
namespace NanaBox
{
// This is the exact legacy message emitted only by the configuration
// writer's expected-content comparison. Other errors may share the HRESULT.
inline constexpr std::wstring_view ConfigurationWriteConflictEnglish =
    L"The configuration file was changed by another editor. Reload it before saving.";

inline constexpr bool IsConfigurationWriteConflict(
    bool RevisionMismatch, std::wstring_view Message) noexcept
{
    return RevisionMismatch && Message == ConfigurationWriteConflictEnglish;
}
}
