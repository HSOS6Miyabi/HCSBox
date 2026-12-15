# Delegated cold start: native host input proof

Delegated Start is still disabled. The storage proof is exercised only by
fixtures until the exact service, worker, ACL and failure behavior can be
verified in Windows. Ordinary administrator Start does not use this policy.

The initial proof admits the actual typed Linux kernel and initrd, ISO media,
ordinary local VHD/VHDX disks and differencing chains, and separate existing
VMGS and runtime state files. These are not replaced by a diskless fixture.
The administrator must provision the state files inside trusted storage; this
path does not create state files or change an existing deployment's ACLs to
make it eligible. An anchored worker holds the exact startup recipe and proof,
retains file identifiers and no-delete handles through native Create/Start,
and checks the absolute paths in the actual emitted HCS document. SCSI and
state ACL grants use the same bound paths. The proof temporarily retains
deny-write handles while describing and validating disk metadata and permits
writes to the approved native disk/state files only at the creation boundary.
This is a local startup proof, not a storage snapshot or migration final cut.

Each differencing link is observed with NO_PARENTS before native chain
resolution. The proof bounds the locator list, resolves relative and local
volume/drive names without accepting remote or ambiguous names, protects
every filesystem ancestor, and compares the returned provider parent to the
retained file and linkage identity. A missing alternate location is safe only
while its nearest existing parent cannot be written by an ordinary user.
See the [Microsoft VHDX locator contract](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-vhdx/b6332a98-624d-46b8-bd0e-b77b573662f9)
and [native virtual-disk open flags](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-open_virtual_disk_flag).

Expert JSON, physical attachment, PMem, PCI/GPU, host shares, guest filesystem
sharing, mirrored networking, configured host serial pipes, resumed
execution and automatic startup checkpointing are outside this contract.
Mutable paths must not have nonadministrator writer ACEs at initial admission.
A grant performed by HCS on a retained file is checked immediately, must
preserve ownership, and must agree on any provider-added writable VM account
across all inputs; the resulting ACL is checked again before Create. The
platform documents an internally derived
[VM account](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsgrantvmaccess),
so the code does not guess it from a friendly name or accept arbitrary
pre-existing VM ACLs. A subsequent cold start can use an independently
[confirmed permission receipt](DelegatedColdStartAclReceipts.md) for exactly
the same registered VM and file. Legacy grants without receipts are not
adopted, and native reuse is still awaiting Windows acceptance.

The portable fixture covers multilevel chains, protected absence, competing
parents, local identity drift, malformed locator data, and alias conflicts.
Before enabling the endpoint, a single controlled Windows acceptance batch
must verify native handle-sharing/ACL behavior, actual fixed and differencing
disk + ISO or kernel/initrd boot, admission refusal without side effects,
strongly scoped repeat authorization, and persisted supervisor recovery.
