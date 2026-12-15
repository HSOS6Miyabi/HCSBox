#pragma once

#include <string_view>

namespace NanaBox::NativeDirectBootEditor
{
    enum class Issue { None, Guest, SecureBoot, UefiConsole, KernelPath, InitrdPath, CommandLine };

    inline bool LocalDrivePath(std::string_view path)
    {
        if (path.size() <= 3 || path.size() > 32767 ||
            path.find('\0') != path.npos || path.find(':', 2) != path.npos ||
            path.find_first_of("*?\r\n") != path.npos)
            return false;
        char const letter = path.front();
        return ((letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z')) &&
            path[1] == ':' && (path[2] == '\\' || path[2] == '/');
    }

    inline Issue Validate(bool linux, bool secureBoot, bool uefiConsole,
        std::string_view kernel, std::string_view initrd, std::string_view commandLine)
    {
        if (!linux) return Issue::Guest;
        if (secureBoot) return Issue::SecureBoot;
        if (uefiConsole) return Issue::UefiConsole;
        if (!LocalDrivePath(kernel)) return Issue::KernelPath;
        if (!initrd.empty() && !LocalDrivePath(initrd)) return Issue::InitrdPath;
        if (commandLine.size() > 32767 ||
            commandLine.find_first_of(std::string_view("\0\r\n", 3)) != commandLine.npos)
            return Issue::CommandLine;
        return Issue::None;
    }
}
