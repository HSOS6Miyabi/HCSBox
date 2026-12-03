#!/bin/sh
# Build-only recipe for Luna, not executed by author.
# Invoke INSIDE the quay.io/pypa/manylinux2014_x86_64 build-only environment.
set -eu
: "${DIRECTX_HEADERS_ROOT:?set existing official DirectX-Headers root}"
: "${PROBE_SOURCE_DIR:?set external probe draft directory}"
: "${PROBE_OUTPUT_DIR:?set external build output directory}"
CXX=${CXX:-g++}
mkdir -p "$PROBE_OUTPUT_DIR"
"$CXX" -std=c++17 -O2 -fno-exceptions -fno-rtti -static-libstdc++ -static-libgcc \
  -I"$DIRECTX_HEADERS_ROOT/include" -I"$DIRECTX_HEADERS_ROOT/include/wsl/stubs" \
  "$PROBE_SOURCE_DIR/IntelD3D12Probe.cpp" \
  "$DIRECTX_HEADERS_ROOT/src/dxguids.cpp" -ldl -pthread -lrt \
  -o "$PROBE_OUTPUT_DIR/intel-d3d12-probe-linux-x64"
# Inspect only: this script never executes the resulting binary or any GPU call.
readelf -lW "$PROBE_OUTPUT_DIR/intel-d3d12-probe-linux-x64" > "$PROBE_OUTPUT_DIR/interpreter.txt"
readelf --version-info -W "$PROBE_OUTPUT_DIR/intel-d3d12-probe-linux-x64" > "$PROBE_OUTPUT_DIR/symbol-versions.txt"
readelf -dW "$PROBE_OUTPUT_DIR/intel-d3d12-probe-linux-x64" > "$PROBE_OUTPUT_DIR/needed.txt"
sha256sum "$PROBE_OUTPUT_DIR/intel-d3d12-probe-linux-x64" > "$PROBE_OUTPUT_DIR/SHA256.txt"
