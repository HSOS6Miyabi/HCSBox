# WSL GPU mount reference

NanaBox's direct Linux GPU mode follows WSL's host-driver projection rather than requiring driver package copies into the guest.

The WSL host exposes three read-only Plan9 shares: Windows DriverStore/FileRepository, inbox System32/lxss/lib, and the installed WSL package's lib directory. The Linux init combines packaged and inbox libraries with overlayfs: packaged libraries have priority, while inbox vendor libraries and tools remain visible. The combined view is exposed at /usr/lib/wsl/lib; the driver share is exposed at /usr/lib/wsl/drivers. This is a filesystem projection, not a Go component or a copy of the full driver package.

The inspected WSL container-init path also registers /usr/lib/wsl/lib with the dynamic loader and uses a read-only recursive bind for its GPU directories. NanaBox must retain its guest-specific loader/profile integration; a successful absolute-path nvidia-smi query with temporary environment variables does not prove automatic discovery or CUDA/video workload support.

Implementation status: NanaBox now implements a read-only directory-level overlay with packaged libraries before inbox libraries, plus the previous three-file bind layout as an explicit compatibility fallback after a real unsupported-overlay result. The mount intent records namespace and lower-mount identities before publication. This source implementation still requires actual guest overlay/9P compatibility and both-vendor workload validation. Package-copy mode is retained separately.

Official source references (inspected revision ead9ff6519bd48d0195280689d5b41841b9c5ca3):

- https://github.com/microsoft/WSL/blob/ead9ff6519bd48d0195280689d5b41841b9c5ca3/src/windows/service/exe/WslCoreVm.cpp (GPU share creation)
- https://github.com/microsoft/WSL/blob/ead9ff6519bd48d0195280689d5b41841b9c5ca3/src/linux/init/main.cpp (packaged:inbox overlay and share mounts)
- https://github.com/microsoft/WSL/blob/ead9ff6519bd48d0195280689d5b41841b9c5ca3/src/linux/init/WSLCInit.cpp (container GPU mounts and dynamic-loader registration)