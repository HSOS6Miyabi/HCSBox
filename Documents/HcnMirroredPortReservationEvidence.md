# Mirrored HCN reservation ownership evidence

The mirrored worker now treats a port or range as owned only after the native
reservation returns exact S_OK and a usable non-null handle. That rule
covers the initial range, explicit ports, guest bind coordination and the
observed-listener reconciliation. A missing handle cannot be cached, renew
a lease, acknowledge a bind or present a successful synchronized state.
A failed or otherwise contradictory call does not define ownership of its
opaque out-value. A non-null value on such a result is neither stored nor
released. It quarantines reservation work for that owner, as does success
without a valid handle. Only known-owned reservations are eligible for
ordinary teardown; inspection and deliberate owner recovery remain separate.

Only the documented HCN port-already-exists code and the Winsock
address-in-use HRESULT are presented as port conflicts. Access errors,
other native failures and invalid success results remain unavailable. A
general failure during listener reconciliation is exposed rather than
reported as successful synchronization with ordinary port conflicts.

The documented [reserve](https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcnreserveguestnetworkserviceport)
and [release](https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcnreleaseguestnetworkserviceportreservationhandle)
ABI returns HRESULT; the release contract is for a reservation handle,
not an unverified value from failure. See [HCN status codes](https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcnhresult).
The portable fixture injects native-shaped outcomes and verifies production
call-site wiring. A final isolated Windows acceptance should confirm
ordinary successful HCN allocation/release, a real controlled occupied port,
an unavailable HCN service, and absence of bind acknowledgements without
owned handles. This does not add reservation authority, alter network
scope or use a new guest interception backend.
