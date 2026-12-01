#!/bin/sh
set -eu
repository=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT HUP INT TERM
${CXX:-g++} -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    "$repository/Tests/GuestLinuxCloseDescriptorsTests.cpp" -o "$temporary/guest-linux-close-descriptors-tests"
"$temporary/guest-linux-close-descriptors-tests"
