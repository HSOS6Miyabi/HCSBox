"""Generate a migration byte manifest from an already-quiescent offline export.

Reads an independently pinned source-layout.json and regular files only.
Does not quiesce a VM, create a snapshot, copy data, fence writers or authorize
migration. Redirect stdout to a file only outside the source export.
"""
import argparse
import hashlib
import json
import os
import sys
import uuid
from contextlib import ExitStack, nullcontext

sys.dont_write_bytecode = True
from VerifyMigrationStage import (
    IDS, LEAF, LIMIT, SHA256, SINGLE, identity, opened, regular, require, require_windows_destination_leaf, scsi_coordinate, unique_object,
)

LAYOUT = "source-layout.json"


def open_root(stack, root):
    parts = root.split("/")
    require(2 <= len(parts) <= 65 and parts[0] == "" and
            all(p not in ("", ".", "..") for p in parts[1:]),
            "use a canonical absolute export directory")
    flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
    directory = opened(stack, "/", flags)
    for part in parts[1:]:
        directory = opened(stack, part, flags, dir_fd=directory)
    return directory


def canonical_id(value):
    parsed = uuid.UUID(value)
    require(parsed.int and str(parsed) == value, "noncanonical identity")
    return value


def check_leaf(value):
    require(isinstance(value, str) and LEAF.fullmatch(value) and not value.endswith("."),
            "invalid mapped leaf name")


def generate(root, expected, *, max_bytes=None, begin=None, copy_member=None, expected_members=None, expected_header=None,
             windows_destination_names=False):
    require(sys.platform == "linux" and hasattr(os, "O_PATH"), "Linux descriptor pinning required")
    require(SHA256.fullmatch(expected), "invalid expected layout digest")
    with ExitStack() as stack:
        directory = open_root(stack, root)
        directory_state = identity(os.fstat(directory))
        layout, layout_state = regular(stack, directory, LAYOUT)
        require(0 < layout_state.st_size <= 256 * 1024, "invalid layout size")
        with os.fdopen(os.dup(layout), "rb") as source:
            raw = source.read(256 * 1024 + 1)
        require(hashlib.sha256(raw).hexdigest() == expected, "layout digest mismatch")
        data = json.loads(raw, object_pairs_hook=unique_object)
        require(type(data) is dict and data.keys() == IDS | {"Version", "Members"} and
                type(data["Version"]) is int and data["Version"] in {1, 2}, "invalid layout schema")
        result = {key: canonical_id(data[key]) for key in IDS}
        header = dict(result, Version=data["Version"])
        if expected_header is not None:
            require(type(expected_header.get("Version")) is int and expected_header == header,
                    "manifest version or selected identity does not match pinned source layout")
        members = data["Members"]
        require(type(members) is list and 4 <= len(members) <= LIMIT, "invalid member count")
        sources, destinations = {LAYOUT}, {"stage.json"}
        objects = {(layout_state.st_dev, layout_state.st_ino)}
        roles, chains, planned = set(), {}, []
        has_symbolic = False
        for row in members:
            require(type(row) is dict and type(row.get("Role")) is str, "invalid member")
            role = row["Role"]
            fields = {"Role", "File", "SourceFile"}
            if role == "Scsi":
                controller, lun, depth, symbolic = scsi_coordinate(row, data["Version"], fields)
                has_symbolic = has_symbolic or symbolic
                depths = chains.setdefault((controller, lun), set())
                require(depth not in depths, "duplicate chain member")
                depths.add(depth)
            else:
                require(role in SINGLE and role not in roles and row.keys() == fields,
                        "invalid singleton member")
                roles.add(role)
            source, destination = row["SourceFile"], row["File"]
            check_leaf(source)
            check_leaf(destination)
            if windows_destination_names:
                require_windows_destination_leaf(destination)
            require(source.lower() not in sources and destination.lower() not in destinations,
                    "duplicate mapped leaf")
            sources.add(source.lower())
            destinations.add(destination.lower())
            fd, state = regular(stack, directory, source)
            key = state.st_dev, state.st_ino
            require(key not in objects and 0 < state.st_size <= 1 << 50, "aliased or invalid source member")
            objects.add(key)
            planned.append((row, fd, state))
        require(roles == SINGLE and chains and all(v == set(range(len(v))) for v in chains.values()),
                "required role or parent depth missing")
        require((data["Version"] == 2) == has_symbolic, "wrong version for controller vocabulary")
        total = sum(state.st_size for _, _, state in planned)
        require(max_bytes is None or total <= max_bytes, "source exceeds logical byte limit")
        if expected_members is not None:
            require(tuple(expected_members) == tuple(row["File"] for row, _, _ in planned),
                    "manifest member order or mapping mismatch")
            for row, _, state in planned:
                fields = {key: value for key, value in row.items() if key != "SourceFile"}
                entry = expected_members.get(row["File"], {})
                require(type(entry.get("Size")) is int and entry["Size"] == state.st_size and
                        isinstance(entry.get("Sha256"), str) and SHA256.fullmatch(entry["Sha256"]) and
                        entry.keys() == fields.keys() | {"Size", "Sha256"} and
                        all(type(entry[k]) is type(v) and entry[k] == v for k, v in fields.items()),
                        "manifest mapping or size mismatch")
        if begin is not None:
            begin(total)
        output = []
        for row, fd, state in planned:
            residual = state.st_size
            digest = hashlib.sha256()
            with (copy_member(row["File"]) if copy_member is not None else nullcontext()) as target:
                while residual:
                    chunk = os.read(fd, min(1024 * 1024, residual))
                    require(chunk, "short source member")
                    digest.update(chunk)
                    if target is not None:
                        require(target.write(chunk) == len(chunk), "short destination write")
                    residual -= len(chunk)
                require(not os.read(fd, 1), "source member grew")
                if expected_members is not None:
                    require(digest.hexdigest() == expected_members[row["File"]]["Sha256"],
                            "source member digest mismatch")
            item = {k: v for k, v in row.items() if k != "SourceFile"}
            output.append(dict(item, Size=state.st_size, Sha256=digest.hexdigest()))
        for name, fd, state in [(LAYOUT, layout, layout_state)] + [
                (row["SourceFile"], fd, state) for row, fd, state in planned]:
            require(identity(os.fstat(fd)) == identity(state) ==
                    identity(os.stat(name, dir_fd=directory, follow_symlinks=False)),
                    "source changed during manifest generation")
        require(identity(os.fstat(directory)) == directory_state ==
                identity(os.fstat(open_root(stack, root))), "export directory changed")
        return dict(header, Members=output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("offline_export")
    parser.add_argument("expected_layout_sha256")
    parser.add_argument("--windows-destination-names", action="store_true")
    args = parser.parse_args()
    try:
        print(json.dumps(generate(args.offline_export, args.expected_layout_sha256,
                                 windows_destination_names=args.windows_destination_names),
                         sort_keys=True, separators=(",", ":")))
    except (OSError, ValueError, TypeError, KeyError, AttributeError, RecursionError):
        print("Offline source manifest failed; no cut, lease or migration is authorized.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
