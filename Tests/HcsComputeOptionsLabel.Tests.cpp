// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) return 2;
    std::string const source{std::istreambuf_iterator<char>(input), {}};
    // The checked Boolean forbids small backing pages; it is not a preference.
    // Check exact bilingual label on that binding, not a duplicate help string.
    if (source.find("{\"ForbidSmallBackingPages\",Text(L\"Forbid small backing pages\",L\"禁止使用小后备页\")}") == std::string::npos)
        return 3;
    if (source.find("Prefer large backing chunks") != std::string::npos ||
        source.find("优先使用较大的后备块") != std::string::npos) return 4;
    std::cout << "Compute option bilingual label: PASS\n";
}
