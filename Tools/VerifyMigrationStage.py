"""Linux offline receipt check; no HCS, transport, mount or writer authority.

Run on an isolated, quiescent staging directory, with the exact manifest
SHA-256 delivered independently by the trusted source. This tool does not
generate that manifest or confirm that its source was quiescent.
"""
import argparse
import hashlib
import json
import os
import re
import stat
import sys
import uuid
from contextlib import ExitStack

LEAF = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}\Z")
SHA256 = re.compile(r"[0-9a-f]{64}\Z")
SINGLE = {"Configuration", "Vmgs", "RuntimeState"}
IDS = {"SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"}
LIMIT = 256
MAX_SOURCE_EXPECTATION = 256 * 1024
HCS_DEFAULT_SCSI = "NanaBox Scsi Controller"
# Native Plan::Describe and RequireExactEnrolledFiles bound this report.
# These caps are not limits on ordinary manifests without a native expectation.
NATIVE_MAX_SCSI_SLOTS = 32
NATIVE_MAX_SCSI_BACKINGS = 128
NATIVE_MAX_ENROLLED_FILES = 64


def require(condition, message):
    if not condition:
        raise ValueError(message)


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate manifest key")
        result[key] = value
    return result


def identity(state):
    return (state.st_dev, state.st_ino, state.st_mode, state.st_nlink, state.st_size,
            state.st_mtime_ns, state.st_ctime_ns)


def opened(stack, path, flags, **kwargs):
    fd = os.open(path, flags, **kwargs)
    stack.callback(os.close, fd)
    return fd


def regular(stack, directory, name):
    # O_PATH does not open a device or FIFO for I/O. Validate that exact
    # object before obtaining a read descriptor through Linux procfs.
    require(isinstance(name, str) and LEAF.fullmatch(name) and not name.endswith("."),
            "invalid member filename")
    pin = opened(stack, name, os.O_PATH | os.O_NOFOLLOW, dir_fd=directory)
    state = os.fstat(pin)
    require(stat.S_ISREG(state.st_mode) and state.st_nlink == 1, "member is not a singly linked regular file")
    fd = opened(stack, f"/proc/self/fd/{pin}", os.O_RDONLY | os.O_NONBLOCK)
    require(identity(os.fstat(fd)) == identity(state), "member changed during open")
    return fd, state


def require_windows_destination_leaf(name):
    # The ASCII grammar also excludes separators, streams, superscript
    # device aliases, trailing spaces and short-name tildes.
    require(type(name) is str and LEAF.fullmatch(name) and not name.endswith("."),
            "unsupported Windows destination leaf")
    stem = name.partition(".")[0].upper()
    require(stem not in {"CON", "PRN", "AUX", "NUL"} and
            re.fullmatch(r"(?:COM|LPT)[1-9]", stem) is None,
            "reserved Windows destination leaf")


def verify_closed_set(directory, expected_names):
    # Names only: never open or inspect unexpected entries.
    remaining = set(expected_names)
    with os.scandir(directory) as entries:
        for entry in entries:
            require(entry.name in remaining, "unexpected staging entry")
            remaining.remove(entry.name)
    require(not remaining, "missing staging entry")


def scsi_coordinate(member, version, common_fields, *, native_limits=False):
    controller = member["ControllerId"]
    fields = common_fields | {"ControllerId", "Lun", "Depth"}
    if "ControllerKind" in member:
        require(version == 2 and member.keys() == fields | {"ControllerKind"} and
                member["ControllerKind"] == "HcsSymbolic" and controller == HCS_DEFAULT_SCSI,
                "unsupported symbolic HCS controller")
        symbolic = True
    else:
        require(member.keys() == fields, "invalid SCSI member")
        parsed = uuid.UUID(controller)
        require(parsed.int and str(parsed) == controller, "undeclared or noncanonical controller")
        symbolic = False
    lun, depth = member["Lun"], member["Depth"]
    max_lun, max_depth = (64, 32) if native_limits or version == 2 else (256, LIMIT)
    require(type(lun) is int and 0 <= lun < max_lun and type(depth) is int and 0 <= depth < max_depth,
            "invalid slot or chain depth")
    return controller, lun, depth, symbolic


def compare_source_expectation(data, expectation_bytes, expected_digest):
    require(type(expectation_bytes) is bytes and 0 < len(expectation_bytes) <= MAX_SOURCE_EXPECTATION,
            "invalid source expectation size")
    require(SHA256.fullmatch(expected_digest) and hashlib.sha256(expectation_bytes).hexdigest() == expected_digest,
            "source expectation digest mismatch")
    source = json.loads(expectation_bytes, object_pairs_hook=unique_object)
    require(type(source) is dict and
            source.keys() == IDS | {"Version", "SourceRuntimeScope", "ConfigurationSha256", "Members"} and
            type(source["Version"]) is int and source["Version"] == data["Version"] and
            source["SourceRuntimeScope"] == "EnrolledHistorical",
            "invalid source expectation schema")
    require(all(source[key] == data[key] for key in IDS), "native source expectation identity mismatch")
    require(type(source["ConfigurationSha256"]) is str and SHA256.fullmatch(source["ConfigurationSha256"]),
            "invalid source configuration digest")

    def key(member):
        role = member["Role"]
        if role == "Scsi":
            return role, member["ControllerId"], member["Lun"], member["Depth"]
        return role,

    staged = {key(member): member for member in data["Members"]}
    require(staged[("Configuration",)]["Sha256"] == source["ConfigurationSha256"],
            "staged configuration bytes differ from inspected source configuration")
    members = source["Members"]
    require(type(members) is list and len(members) == len(staged), "native source member count mismatch")
    seen, groups, chain_groups = set(), {}, set()
    scsi_groups = {}
    has_symbolic = False
    for member in members:
        require(type(member) is dict and type(member.get("Role")) is str, "invalid native source member")
        fields = {"Role", "BackingGroup"}
        if member["Role"] == "Scsi":
            _, _, _, symbolic = scsi_coordinate(member, source["Version"], fields, native_limits=True)
            has_symbolic = has_symbolic or symbolic
        else:
            require(member["Role"] in SINGLE and member.keys() == fields, "invalid native source role")
        member_key = key(member)
        require(member_key in staged and member_key not in seen, "native source slot or role mismatch")
        seen.add(member_key)
        group = member["BackingGroup"]
        require(type(group) is int and 0 <= group < len(members), "invalid report-local backing group")
        leaf = member["Role"] != "Scsi" or member["Depth"] == 0
        if member["Role"] == "Scsi":
            scsi_groups[member_key[1:]] = group
        if not leaf:
            chain_group = (member["ControllerId"], member["Lun"], group)
            require(chain_group not in chain_groups, "repeated parent group in one chain")
            chain_groups.add(chain_group)
        target = staged[member_key]
        content = target["Size"], target["Sha256"]
        if group in groups:
            first_leaf, first_content = groups[group]
            require(not leaf and not first_leaf and content == first_content,
                    "source backing group does not match staged parent byte receipts")
        else:
            groups[group] = leaf, content
    require(seen == staged.keys() and (source["Version"] == 2) == has_symbolic,
            "native source member or symbolic controller mismatch")
    slots = {(controller, lun) for controller, lun, _ in scsi_groups}
    # One of these distinct groups is Configuration, bound separately by the
    # native enrollment. Shared ancestors count once in that enrollment.
    require(1 <= len(slots) <= NATIVE_MAX_SCSI_SLOTS and
            len(scsi_groups) <= NATIVE_MAX_SCSI_BACKINGS and
            1 <= len(groups) - 1 <= NATIVE_MAX_ENROLLED_FILES,
            "native source expectation exceeds producer topology or enrollment limits")
    # Byte equality of a repeated parent is not a coherent history when its
    # next backing group (or the fact that it is a base) differs across slots.
    parents = {}
    for (controller, lun, depth), group in scsi_groups.items():
        parent = scsi_groups.get((controller, lun, depth + 1))
        require(parents.setdefault(group, parent) == parent, "inconsistent native backing group history")


def verify(root, expected, *, expected_ids=None, source_expectation=None,
           windows_destination_names=False, max_logical_bytes=None):
    require(sys.platform == "linux" and hasattr(os, "O_PATH"), "Linux descriptor pinning required")
    require(SHA256.fullmatch(expected), "invalid expected manifest digest")
    require(max_logical_bytes is None or (type(max_logical_bytes) is int and
            0 < max_logical_bytes <= LIMIT * (1 << 50)), "invalid logical-byte budget")
    if expected_ids is not None:
        require(expected_ids.keys() == IDS, "select all four expected staging identities")
        for value in expected_ids.values():
            parsed = uuid.UUID(value)
            require(parsed.int and str(parsed) == value, "invalid expected staging identity")
    parts = root.split("/")
    require(parts[0] == "" and 2 <= len(parts) <= 65 and all(p not in ("", ".", "..") for p in parts[1:]),
            "use a canonical absolute staging directory")
    with ExitStack() as stack:
        flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
        directory = opened(stack, "/", flags)
        for part in parts[1:]:
            directory = opened(stack, part, flags, dir_fd=directory)
        directory_state = identity(os.fstat(directory))
        manifest, mstate = regular(stack, directory, "stage.json")
        require(0 < mstate.st_size <= 256 * 1024, "invalid manifest size")
        with os.fdopen(os.dup(manifest), "rb") as source:
            raw = source.read(256 * 1024 + 1)
        require(hashlib.sha256(raw).hexdigest() == expected, "manifest digest mismatch")
        data = json.loads(raw, object_pairs_hook=unique_object)
        require(type(data) is dict and data.keys() == IDS | {"Version", "Members"} and
                type(data["Version"]) is int and data["Version"] in {1, 2}, "invalid manifest schema")
        for key in IDS:
            value = uuid.UUID(data[key])
            require(value.int and str(value) == data[key], "noncanonical identity")
            if expected_ids is not None:
                require(data[key] == expected_ids[key], "selected identity differs from manifest")
        members = data["Members"]
        require(type(members) is list and 4 <= len(members) <= LIMIT, "invalid member count")
        roles, chains = set(), {}
        has_symbolic = False
        names, objects = {"stage.json"}, {(mstate.st_dev, mstate.st_ino)}
        expected_names, planned = {"stage.json"}, []
        witnesses = [("stage.json", manifest, identity(mstate))]
        for entry in members:
            require(type(entry) is dict and "Role" in entry, "invalid member")
            role = entry["Role"]
            fields = {"Role", "File", "Size", "Sha256"}
            if role == "Scsi":
                controller, lun, depth, symbolic = scsi_coordinate(entry, data["Version"], fields)
                has_symbolic = has_symbolic or symbolic
                chain = chains.setdefault((controller, lun), set())
                require(depth not in chain, "duplicate chain member")
                chain.add(depth)
            else:
                require(role in SINGLE and role not in roles and entry.keys() == fields, "invalid singleton member")
                roles.add(role)
            name, size, digest = entry["File"], entry["Size"], entry["Sha256"]
            require(type(name) is str and name.lower() not in names, "duplicate filename")
            require(type(size) is int and 0 < size <= 1 << 50 and
                    type(digest) is str and SHA256.fullmatch(digest), "invalid file receipt")
            names.add(name.lower())
            if windows_destination_names:
                require_windows_destination_leaf(name)
            expected_names.add(name)
            planned.append((name, size, digest))
        require(roles == SINGLE and chains and all(v == set(range(len(v))) for v in chains.values()),
                "required member or parent depth missing")
        require((data["Version"] == 2) == has_symbolic, "wrong version for controller vocabulary")
        if source_expectation is not None:
            compare_source_expectation(data, *source_expectation)
        logical_bytes = sum(size for _, size, _ in planned)
        require(max_logical_bytes is None or logical_bytes <= max_logical_bytes,
                "staging exceeds logical-byte budget")
        verify_closed_set(directory, expected_names)
        for name, size, digest in planned:
            fd, state = regular(stack, directory, name)
            key = state.st_dev, state.st_ino
            require(key not in objects and state.st_size == size, "aliased member or size mismatch")
            objects.add(key)
            witnesses.append((name, fd, identity(state)))
            h = hashlib.sha256()
            remaining = size
            while remaining:
                chunk = os.read(fd, min(remaining, 1024 * 1024))
                require(chunk, "short member")
                h.update(chunk)
                remaining -= len(chunk)
            require(not os.read(fd, 1) and h.hexdigest() == digest, "member digest mismatch")
        verify_closed_set(directory, expected_names)
        for name, fd, before in witnesses:
            named = os.stat(name, dir_fd=directory, follow_symlinks=False)
            require(identity(os.fstat(fd)) == before == identity(named), "member changed during verification")
        require(identity(os.fstat(directory)) == directory_state, "staging directory changed")
        # Reopen the canonical spelling at the end as well; a renamed or
        # replaced ancestor must not yield a receipt for the old destination.
        named_directory = opened(stack, "/", flags)
        for part in parts[1:]:
            named_directory = opened(stack, part, flags, dir_fd=named_directory)
        require(identity(os.fstat(named_directory)) == directory_state, "staging path changed")
        return dict({key: data[key] for key in sorted(IDS)}, OfflineBytesVerified=True, ClosedStageVerified=True,
                    SelectedIdentitiesVerified=expected_ids is not None,
                    NativeSourceExpectationVerified=source_expectation is not None,
                    WindowsDestinationLeafNamesVerified=windows_destination_names,
                    LogicalBytesVerified=logical_bytes, ManifestSha256=expected, Members=len(members), StorageConsistencyVerified=False,
                    ForwardMigrationEligible=False, WriterAuthorized=False)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("stage")
    cli.add_argument("expected_manifest_sha256")
    cli.add_argument("--max-logical-bytes", type=int,
                     help="refuse to open staged members above this aggregate size")
    cli.add_argument("--windows-destination-names", action="store_true")
    cli.add_argument("--expected-source-expectation-sha256",
                     help="independent SHA-256 of exact native OfflineStageExpectation JSON on stdin")
    identity_options = {
        "SessionId": "session_id", "SourceRuntimeId": "source_runtime_id",
        "TargetNamespaceId": "target_namespace_id", "TargetKernelId": "target_kernel_id",
    }
    for field in identity_options.values():
        cli.add_argument("--expected-" + field.replace("_", "-"))
    arguments = cli.parse_args()
    expected_ids = {key: getattr(arguments, "expected_" + field)
                    for key, field in identity_options.items()}
    if all(value is None for value in expected_ids.values()):
        expected_ids = None
    try:
        source_expectation = None
        digest = arguments.expected_source_expectation_sha256
        if digest is not None:
            require(SHA256.fullmatch(digest), "invalid source expectation digest")
            source_expectation = (sys.stdin.buffer.read(MAX_SOURCE_EXPECTATION + 1), digest)
        report = verify(arguments.stage, arguments.expected_manifest_sha256,
                        expected_ids=expected_ids, source_expectation=source_expectation,
                        windows_destination_names=arguments.windows_destination_names,
                        max_logical_bytes=arguments.max_logical_bytes)
        if source_expectation is not None:
            report["NativeSourceExpectationSha256"] = digest
        print(json.dumps(report, sort_keys=True))
    except (OSError, ValueError, TypeError, KeyError, AttributeError, RecursionError):
        print("Offline staging verification failed; no writer or migration is authorized.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
