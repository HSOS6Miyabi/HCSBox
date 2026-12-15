# Dormant native work: cold Start and Windows guest updates

The development source includes portable models, native adapters, and negative
tests for two unfinished routes. They are not supported features in this build.

- **Delegated cold Start:** the existing registered v1 runtime RPC contract stays
  unchanged. The local launcher refuses the operation. The runtime and storage
  gates deny execution; persisted delegated intent is shown as unavailable and
  cannot be adopted, silently removed, or reused by an ordinary power/policy edit.
  The portable harness neither starts an executable through that route nor
  touches real disks, services, ACLs or VMs.
- **Native Windows guest online update:** the detached worker, publisher-trust
  loading, and authenticated handoff adapters remain unreachable from the public
  route. Legacy dispatch and its existing installed-service update engine are
  unchanged. A generation-counter observation alone is neither restore coverage
  nor an update permit. Signing fixtures use test-only inputs; no production
  publisher was registered. The deterministic signing success fixture needs an
  OpenSSL 3.2+ provider with `nonce-type:1`; on a provider that explicitly
  rejects that parameter, the fixture verifies the refusal before skipping
  the positive signature check. The other negative cases still run.

An ordinary build, an MSVC syntax check, or a portable fixture does not establish
native acceptance, grant authority, or authorize signing, real service operations
or runtime activation.
