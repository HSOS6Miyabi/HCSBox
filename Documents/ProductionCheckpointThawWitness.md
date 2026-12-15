# Production checkpoint thaw witness

An exact HCS continuation can already be running when its host controller loses
the result of the guest thaw. When the checkpoint catalog is already committed,
the production workflow optionally writes an intent into its protected journal
before sending the original token-authorized thaw. The intent binds the original
guest epoch and operation nonce, the exact new HCS runtime epoch, and the exact
running configuration bytes. It is not proof of thaw and does not persist the
lease token.

The existing explicit pending-save reconcile action can query this result if
the original in-process context is unavailable. This path requires the exact
committed operation and revision, the unchanged pinned configuration, and two
native reads confirming the same running HCS continuation around a read-only
Guest Tool request. The guest only reports a receipt of an already confirmed
thaw of that epoch and nonce; it does not send or retry the thaw. This works only
with a compatible Guest Tool and within its short-lived (at most 90 seconds)
receipt window. A later freeze or a guest agent restart clears the receipt.

Positive evidence updates only the protected journal. Starting or resuming a
VM, repeating the native save, changing storage, and deleting artifacts are not
part of this branch. The existing stopped-owner reconciliation remains separate.
If the native owner has exited (including when HCS terminates a VM on its last
handle closing), the exact receipt is missing or expired, or any identity or
catalog check fails, the journal remains fenced. No inference is made from
guest absence, helper expiry, or saved-state file existence.
