# Guest GPU environment compatibility hook

`GuestTool/GuestGpuEnvironmentCompatibility.sh` maintains the login-profile and
loader-configuration hooks used by the Linux guest package. The v2 profile
block supports both a live Plan9-mounted `/usr/lib/wsl/lib` and an offline GPU
package registered through
`/etc/ld.so.conf.d/90-nanabox-gpu-package.conf`.

For offline packages, the login hook reads only bounded directory lines from
the loader configuration. It requires the NanaBox-owned header, a root-owned
non-group/world-writable regular file, canonical package paths, and one
32-character package identifier. It never sources a package profile or runs
package-provided commands. Library and compiler search paths are added
idempotently; the package `linux/bin` directory is added to `PATH` only when it
exists.

The installer migrates only the exact known v1 profile block to v2. Edited,
duplicate, mixed, or unknown marker blocks fail closed and remain untouched.
Disabling live Plan9 compatibility leaves the separately installed offline
GPU package hooks intact.

Run the isolated regression suite from WSL as root:

```sh
sh Tests/GuestGpuEnvironmentCompatibility.Tests.sh
```

The test sources a path-remapped copy of the hook under a private temporary
root. It does not modify the WSL instance's real `/etc/profile` or loader
configuration.
