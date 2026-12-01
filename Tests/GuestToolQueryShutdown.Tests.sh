#!/bin/sh
set -eu

repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM

${CXX:-g++} -std=c++17 -O2 -pthread \
    "$repo_dir/Tests/GuestToolQueryShutdown.Tests.cpp" -lcrypto \
    -o "$build_dir/guest-tool-query-shutdown-tests"
"$build_dir/guest-tool-query-shutdown-tests"
