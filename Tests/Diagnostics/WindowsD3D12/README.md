# Windows guest Intel D3D12 diagnostic (source only)

In an ordinary x64 Native Tools prompt with MSVC and the Windows SDK:

```bat
cl /nologo /std:c++17 /EHsc /W4 /WX IntelD3D12Probe.cpp /link dxgi.lib d3d12.lib d3dcompiler.lib bcrypt.lib
```

Building does not use a GPU. Only in a separately authorized isolated Windows
guest acceptance batch, supply the guest-visible DXGI LUID (eight hex digits
for HighPart, colon, eight for LowPart), collected independently from the
expected Intel GPU-PV adapter in the same guest boot:

```bat
IntelD3D12Probe.exe prepare 00000000:12345678
IntelD3D12Probe.exe workload 00000000:12345678
```

The example LUID is a placeholder. No enumeration fallback, WARP, deployment,
driver setup, or automatic retries. Prepare verifies only exact hardware identity
and a null-output D3D12 capability probe (expect S_FALSE), not device creation.
Workload additionally checks actual device LUID, dispatches a compute shader
with 64 outputs salted by an OS-generated per-run nonce, waits for its fence, and verifies every arithmetic result
read back. Require both process exit 0 and `workload.readback-verified` for
workload evidence. Dropped-device, timeout and mismatch are distinct results.
Use an external process timeout: the five-second internal fence deadline
cannot interrupt a blocked graphics runtime call or object teardown. Do not
retry automatically on a hang. Record guest boot and driver identity with the
trace; the guest-local LUID is not host-side proof of GPU-PV partition binding.
No claim about codecs, performance, or general app acceleration follows.

Portable fixture (no Windows or GPU calls):

```sh
c++ -std=c++17 -Wall -Wextra -Werror ProbeModel.Tests.cpp -o /tmp/hcs-gpu-model
/tmp/hcs-gpu-model
```
