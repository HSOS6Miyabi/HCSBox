#!/bin/sh
set -eu

repository=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output=${TMPDIR:-/tmp}/GuestMemoryTelemetry.Tests.$$
trap 'rm -f "$output"' EXIT HUP INT TERM

g++ -std=c++17 -Wall -Wextra -Werror \
    -I "$repository/GuestTool" \
    "$repository/Tests/GuestMemoryTelemetry.Tests.cpp" \
    -o "$output"
"$output"
