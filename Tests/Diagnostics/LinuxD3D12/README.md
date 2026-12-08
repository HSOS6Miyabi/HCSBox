# Linux D3D12 diagnostic

This optional diagnostic uses Microsoft's typed DirectX interfaces to select an
Intel hardware adapter, create a device and submit a 256-byte GPU copy. It waits
for the queue fence and compares every returned byte. Device creation alone is
not a successful workload result.

The **Build Linux D3D12 diagnostic** workflow builds on a glibc 2.17
baseline using a pinned DirectX-Headers revision. It only compiles the executable;
it does not run GPU operations. The probe is separate from GuestTool's static
musl build because vendor DirectX libraries use the glibc loader.
Changes to this diagnostic trigger the compile-only workflow; manual dispatch
also permits selecting a different exact DirectX-Headers commit.

Run one operation at a time on a Linux guest with the WSL GPU libraries mounted:

```sh
./intel-d3d12-probe-linux-x64 11_0 device
./intel-d3d12-probe-linux-x64 11_0 copy
```

`1_0_CORE` is an explicit alternative feature-level argument, not an automatic
retry. Calls emit flushed stage records before and after native operations, and
the copy result is emitted before releasing interfaces. A stuck driver call or
cleanup can therefore be distinguished from a failed device creation. The fence
poll has a time limit; native calls themselves require an external process
timeout when used in automation. Copy success does not establish video codec or
application acceleration support.

The probe records the selected adapter's driver version, UTF-8 description,
kernel driver model and instance LUID as bounded, exact hexadecimal property
bytes, with each query's HRESULT. Unsupported properties do not prevent the
device attempt. Before actual creation it also records a null-output preflight
HRESULT for the same adapter and feature level. This separates capability
preflight from actual device creation; neither establishes workload success.
Microsoft documents successful null-output preflight as `S_FALSE`.
[D3D12CreateDevice](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-d3d12createdevice)
and [DXCore adapter properties](https://learn.microsoft.com/en-us/windows/win32/api/dxcore_interface/ne-dxcore_interface-dxcoreadapterproperty)
describe these calls. These additional diagnostics have not yet been executed
against Intel hardware. A timeout cannot guarantee cancellation of a blocked
kernel driver operation; do not launch repeated probes after a cleanup hang.
