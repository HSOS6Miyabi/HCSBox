// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ConfigurationConflictMessage.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
std::string Read(std::filesystem::path const& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    return {std::istreambuf_iterator<char>(input), {}};
}

bool Contains(std::string const& text, std::string_view expected)
{
    return text.find(expected) != std::string::npos;
}
}

int main(int argc, char** argv)
{
    using NanaBox::IsConfigurationWriteConflict;
    constexpr std::wstring_view Original =
        L"The configuration file was changed by another editor. Reload it before saving.";
    static_assert(IsConfigurationWriteConflict(true, Original));
    static_assert(!IsConfigurationWriteConflict(false, Original));
    static_assert(!IsConfigurationWriteConflict(true, L"The checkpoint journal changed during reference recovery."));
    static_assert(!IsConfigurationWriteConflict(true, L""));
    static_assert(!IsConfigurationWriteConflict(true,
        L"The configuration file was changed by another editor."));
    static_assert(!IsConfigurationWriteConflict(true,
        L"The configuration file was changed by another editor. Reload it before saving. Extra detail"));

    if (argc != 2) return 1;
    std::filesystem::path root(argv[1]);
    std::string_view const English =
        "The configuration file was changed by another editor. Reload it before saving.";
    std::u8string_view const Chinese =
        u8"\u914d\u7f6e\u6587\u4ef6\u5df2\u88ab\u5176\u4ed6\u7f16\u8f91\u5668\u4fee\u6539\u3002"
        u8"\u8bf7\u91cd\u65b0\u52a0\u8f7d\u540e\u518d\u4fdd\u5b58\u3002";
    auto ChineseBytes = std::string(reinterpret_cast<char const*>(Chinese.data()), Chinese.size());
    std::string const resourcePrefix = "<data name=\"ConfigurationWriteConflict\" xml:space=\"preserve\"><value>";
    auto const en = Read(root / "NanaBox/Strings/en/VirtualMachineSettingsPage.resw");
    auto const zh = Read(root / "NanaBox/Strings/zh-Hans/VirtualMachineSettingsPage.resw");
    if (!Contains(en, resourcePrefix + std::string(English) + "</value></data>") ||
        !Contains(zh, resourcePrefix + ChineseBytes + "</value></data>")) return 2;

    // Keep the portable fallback and the PRI messages equal.
    auto const fallback = Read(root / "NanaBox/SettingsText.h");
    auto const fallbackEntry = std::string("{L\"ConfigurationWriteConflict\", L\"") +
        std::string(English) + R"(", L"\u914d\u7f6e\u6587\u4ef6\u5df2\u88ab\u5176\u4ed6\u7f16\u8f91\u5668\u4fee\u6539\u3002\u8bf7\u91cd\u65b0\u52a0\u8f7d\u540e\u518d\u4fdd\u5b58\u3002"})";
    if (!Contains(fallback, fallbackEntry)) return 3;

    auto const writer = Read(root / "NanaBox/Utils.cpp");
    if (!Contains(writer, English)) return 4;
    auto const ui = Read(root / "NanaBox/VirtualMachineSettingsPage.cpp");
    if (!Contains(ui, "::NanaBox::IsConfigurationWriteConflict(") ||
        !Contains(ui, "Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)") ||
        !Contains(ui, "::GetSettingsString(L\"ConfigurationWriteConflict\")") ||
        !Contains(ui, "this->ConfigurationStatusTextBox().Text(Message);")) return 5;
    std::cout << "Configuration conflict bilingual UI selector and resources: PASS\n";
    return 0;
}
