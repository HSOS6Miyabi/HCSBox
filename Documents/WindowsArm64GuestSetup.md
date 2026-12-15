# Windows ARM64 Guest Tool setup media

Select **windows-arm64** in the running guest's **Guest Tool · Installation and
updates** panel, then select **Mount Windows ARM64 installer DVD**. HCSBox
selects and verifies only `WindowsGuestSetup-arm64.zip` from the public release.
The DVD contains the native root `HCSBoxGuestToolSetup.exe` and a README. Open
the launcher inside the **Windows ARM64 guest**. The guest needs no network or
PowerShell for this launcher. HCSBox does not run the installer on the host.

For a host with no network access, obtain the matching archive and independently
verify its release digest on a trusted system. Transfer and extract the single
launcher inside the disposable guest using your approved offline transfer path.
The host's DVD mounting button uses release fetching; it is not a local ZIP
picker. If your configured installation is not accepted by the launcher, use
the trusted full matching Guest Tool distribution and the guest-side native
PowerShell 7 CLI. No ARM64 online maintenance or automatic update is enabled.

Build media after cross-compiling the native launchers:

```powershell
./GuestTool/BuildWindowsGuestTool.ps1 -Architecture arm64 -OutputDirectory ./GuestTool/arm64
./GuestTool/BuildWindowsGuestPackage.ps1 -OutputZip ./Output/GuestPackages/WindowsGuestSetup-arm64.zip
```

The package has exactly one stored root member, the launcher containing its
matching embedded core. The host rejects malformed or non-ARM64 launchers and
does not fall back to an x64 package. The x64 setup and legacy
`WindowsGuestTool-x64.zip` remote-maintenance payloads remain separate.
