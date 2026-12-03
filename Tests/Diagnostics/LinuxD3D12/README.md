# Linux D3D12 diagnostic

This optional diagnostic uses Microsoft's typed DirectX interfaces to select an
Intel hardware adapter, create a device and submit a 256-byte GPU copy. It waits
for the queue fence and compares every returned byte. Device creation alone is
not a successful workload result.

The manual **Build Linux D3D12 diagnostic** workflow builds on a glibc 2.17
baseline using a pinned DirectX-Headers revision. It only compiles the executable;
it does not run GPU operations. The probe is separate from GuestTool's static
musl build because vendor DirectX libraries use the glibc loader.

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
