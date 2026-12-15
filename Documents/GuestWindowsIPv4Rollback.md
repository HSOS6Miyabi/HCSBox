# Scoped Windows guest IPv4 update recovery

The authenticated Guest Tool Windows IPv4 Update still makes persistent
changes only to the guest adapter selected by exact MAC and interface GUID.
The adapter is resolved again before each stage; Guest Tool serializes its
own updates for that adapter. Other software remains outside that lock.

Before changing the selected adapter it snapshots a matching persistent and
active DHCP profile, or one ordinary preferred static IPv4 address plus at most
one ordinary default route. It stores the previous gateway metric, and
distinguishes automatic IPv4 DNS from an explicit ordered per-interface list.
It refuses ambiguous, nonrestorable or mismatched preimages, rather than
dumping or rewriting system-wide network configuration.

After mutation, bounded polling checks persistent and effective mode/address,
the selected adapter's default route, and expected DNS configuration. In DHCP
mode lease acquisition is separate from configuration. On failed application
or readback, a single typed restoration attempts to recover only that
adapter's prior configuration; recovery is reported only after its own
verification. If the identity is lost or recovery cannot be confirmed, the
message asks to inspect before retrying. This is not guaranteed recovery after
a guest or process crash, or for an adapter controlled by another manager.

The fixture extracts the same PowerShell functions used by Guest Tool and
injects mock network queries and command effects. It does not prove actual
Windows driver, netsh or policy-store behavior; confirm in a disposable
Windows guest independently of real host/guest networks.
