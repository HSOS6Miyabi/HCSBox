# Delegated cold start: repeated storage ACL authority

The delegated Start endpoint remains disabled. This extends the typed-input
proof with an administrator/SYSTEM-owned receipt. Neither an RPC caller nor
the existence of a VM SID on a file creates authority.

For a verified registered VM, the receipt is bound to its managed registration,
namespace and persistent HCS kernel ID, and each exact local path, file ID,
creation time, input role and SCSI LUN. Under retained stopped-VM ownership, the
worker captures the ACL from the pinned file and flushes an Intent before the
documented native [HcsGrantVmAccess](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsgrantvmaccess)
call. It checks the same file again. To confirm, native success must be followed
by either an exact no-op or evidence of one explicit, native VM-account ACE
add/increase. Ownership, DACL protection and unrelated ACE bytes/order must
remain unchanged; a provider-added writable account must agree across all
referenced files. It never guesses a VM account from a configured ID.

On another delegated start, the receipt must still match the current protected
registration, actual file identity/path and complete ACL readback. Only that
exact previously confirmed permission is reused. The Windows adapter
independently checks trusted ancestry, reparse/link status and outside
writers. Revocation or ACL drift invalidates reuse rather than being undone.
A recipe without host serial pipes stays that way on the delegated path;
ordinary Start still provisions its normal COM endpoints.

A lost outcome before Confirmed stays fenced, even when the current file ACL
looks like the intended change. A restarted worker can trust a complete
durable Confirmed record only after independently verifying it against the
current file. The native ACL change and receipt cannot be committed in one
atomic operation; ambiguous or foreign state requires explicit administrative
review. There is no automatic replay, ACL repair, or
[HcsRevokeVmAccess](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsrevokevmaccess)
call that might remove a pre-existing ACE.

The ordinary fixture injects publication failure, acknowledgement loss, ACL
drift, token/identity scope mismatch and false evidence. Actual Windows
provider ACL shape, named path/handle sharing, a storage-backed repeated HCS
boot, and failure/recovery behavior remain part of a single controlled
administrator acceptance batch before enabling the endpoint.
