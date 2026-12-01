# Native HCS migration peer transport

`NanaBox/HcsMigrationTransport.h` and `.cpp` provide the concrete
`NanaBox::HcsMigration::AuthenticatedPeerChannel`. They are independent source
files pending deliberate project integration; this change does not alter project
files, shared management entry points, firewall settings, certificate installation,
certificate ACLs, or GuestFS socket tickets. When integrating the `.cpp`, configure
its precompiled-header setting appropriately and keep Winsock2 before Windows
headers. The source carries its Windows library link directives.

## Administrative identity

The channel accepts only a `PeerEnrollment` loaded from the protected host
migration configuration. Construction additionally requires an enabled local
Administrators token. A caller supplying guest JSON cannot construct an enrollment
or set an authenticated boolean. The certificate is resolved by its enrolled
SHA256 fingerprint in read-only `LocalMachine\MY`; no PFX, password, token, private
key bytes, or arbitrary credential callback is accepted. The configured certificate
must be valid now and explicitly allow the TLS role EKU (`clientAuth` for source,
`serverAuth` for destination). Provision private-key access and the matching
enrollment through the existing administrative process before starting a channel.
This transport does not install or change either.

`Connect` (source) and `Accept` (destination) take ownership of an already connected
TCP socket, including failure paths. The host selects and connects its endpoint;
the channel itself opens no remote connections and exposes no remote socket.
The caller owns the Winsock startup lifetime. SChannel negotiates TLS 1.2 with
strong cryptography, explicit credentials, and required client authentication at
the server. Both sides verify the actual peer certificate SHA256 pin and validity
and role EKU after the TLS proof of private-key possession. Pinning is the trust
policy: there is no reliance on arbitrary roots, hostname fallback, or automatic
certificate selection. Removing a pin from protected configuration prevents new
channels; an administrator must cancel an already retained channel to revoke it.

Before a factory returns, both sides exchange and compare the exact encrypted
`PeerBinding::Describe()` plus protocol version, complementary Source/Destination
role, and Control/Memory purpose. This binds session, source runtime epoch, source
and target namespace/kernel identity, target identity, and native session ID for
the channel's entire lifetime. The binding is copied into immutable channel state.
No source memory is read or forwarded before this exchange succeeds.

The protected enrollment Role must agree with Connect/Accept. After the TLS pin
and binding exchange succeeds, each peer durably claims the enrollment for this
Control or Memory purpose using the protected `PeerEnrollment::ClaimChannel`
one-time record. Both peers then exchange encrypted ClaimReady confirmations
before either factory returns. A duplicate claim fails across process restarts.
An interrupted claim consumes that purpose: an administrator must provision a
new session rather than silently reusing uncertain enrollment state.
Establish Control first, then Memory on each host. Concurrent local claims can
contend on the protected store's nonblocking catalog lock and fail closed.

## Control and HCS memory channels

Use one Control channel for `RoundTrip`, or a single server receive/dispatch/send
loop. JSON is UTF-8, length framed, and limited to 1 MiB per frame. `RoundTrip`
serializes request/reply pairs. Do not concurrently mix explicit Send/Receive calls
with RoundTrip: the application owns control message dispatch and correlation.

Create a separate channel with `ChannelPurpose::Memory` on each host, using the
same protected enrollment. Both sides then call `OpenHcsDataBridge` exactly once.
The returned `LocalHcsSocket.Socket` is the local plaintext TCP pair endpoint that
may be passed to `HcsAddResourceToOperation`. Retain its `Lifetime` until HCS has
completed and relinquished the resource. Never close the borrowed Socket yourself.
The other local endpoint belongs to the bridge; the remote TCP socket belongs
only to SChannel. Passing SChannel ciphertext directly to HCS would violate the
HCS stream protocol and is deliberately impossible through this result type.

The pair is bound exclusively to IPv4 loopback on an ephemeral port. Its accepted
peer address and port must match the connector, and the endpoint sockets are
non-inheritable. Two threads pump independent directions with fixed 16 KiB reads
and synchronous writes, so receiver backpressure stops additional source reads.
TLS record storage is bounded by 256 KiB and application frames by 1 MiB; incoming
memory payloads have an additional 16 KiB limit. There is no growing memory queue
or detached thread.

A local receive EOF becomes an encrypted half-close frame. Receiving that frame
shuts down only the local pair's send direction, preserving the other direction
until it also finishes. TLS record truncation, renegotiation, malformed frames,
socket failure, or a partial frame cause cancellation rather than a successful
EOF. Remote socket reads and writes have a 120 second timeout; this is a fail-closed
idle/stall policy, so a migration requiring longer idle intervals must explicitly
revise that policy. Handshake iterations are bounded and check a two minute deadline
(one in-progress socket call may run through its own timeout).

`Cancel()` shuts down the remote socket and both retained local bridge endpoints
to wake blocked remote reads/writes, local backpressure, and local receive. Releasing
the last bridge lifetime also shuts down both local endpoints, cancels the remote
channel, joins both pump threads, and only then closes handles. The owner must
retain a channel during direct method calls, as with other shared service objects.
No destructor terminates a VM or changes migration source/destination fencing.

## Validation boundary

This implementation was reviewed from source only. No compile, real network,
HCS/VM, certificate installation, or ACL mutation was run as part of this change.
Before production integration, the separately authorized synthetic validation
should exercise both TLS roles with ephemeral in-memory credentials through a
test-only internal harness, successful and mismatched pins/bindings/purposes,
missing client certificate, expiry/EKU rejection, fragmented/coalesced records,
large transfers with slow readers, each half-close order, cancellation while blocked,
construction failure, and last-owner teardown. Production factories intentionally
have no injected credential provider or permissive certificate mode.
