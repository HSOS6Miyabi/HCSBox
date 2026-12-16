"""Copy a pinned offline export to a fresh private Linux sibling stage.

Run as an ordinary dedicated operator on trusted local storage. A digest alone
does not prove a source was quiescent. Same-UID operators and administrators
must not mutate either tree concurrently. Failures leave the new directory
disposable: never resume it. A completed stage must still pass the independent
verifier using the original trusted manifest digest.
"""
import argparse
import ctypes
import hashlib
import json
import os
import stat
import sys
from contextlib import ExitStack, contextmanager

sys.dont_write_bytecode = True
from GenerateMigrationStageManifest import check_leaf, generate
from VerifyMigrationStage import (IDS, LIMIT, SHA256, identity, opened, require,
                                  require_windows_destination_leaf, unique_object, verify_closed_set)

DIRECTORY = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW


def node(state):
    return state.st_dev, state.st_ino, state.st_uid, state.st_mode


def protected_parent(stack, path):
    parts = path.split("/")
    require(2 <= len(parts) <= 64 and parts[0] == "" and
            all(p not in ("", ".", "..") for p in parts[1:]), "invalid parent spelling")
    uid = os.geteuid()
    directory = opened(stack, "/", DIRECTORY)
    for part in [""] + parts[1:]:
        if part:
            directory = opened(stack, part, DIRECTORY, dir_fd=directory)
        info = os.fstat(directory)
        require(info.st_uid in (0, uid) and
                (not info.st_mode & 0o022 or (info.st_uid == 0 and info.st_mode & stat.S_ISVTX)),
                "unsafe stage ancestry")
    require(info.st_uid == uid and stat.S_IMODE(info.st_mode) == 0o700, "parent must be caller-owned mode 0700")
    return directory


def no_replace_renamer():
    libc = ctypes.CDLL(None, use_errno=True)
    rename = libc.renameat2
    rename.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint)
    rename.restype = ctypes.c_int
    return rename


def copy_stage(source, stage_name, layout_hash, manifest_hash, max_bytes, raw, *, windows_destination_names=False):
    require(sys.platform == "linux" and hasattr(os, "O_PATH"), "Linux descriptor pinning required")
    require(os.geteuid() != 0, "use an ordinary operator, never root")
    require(SHA256.fullmatch(layout_hash) and SHA256.fullmatch(manifest_hash), "invalid trusted digest")
    require(0 < max_bytes <= 256 * (1 << 50), "invalid logical byte limit")
    require(0 < len(raw) <= 256 * 1024 and hashlib.sha256(raw).hexdigest() == manifest_hash,
            "untrusted manifest input")
    trusted = json.loads(raw, object_pairs_hook=unique_object)
    require(type(trusted) is dict and trusted.keys() == IDS | {"Version", "Members"} and
            type(trusted["Version"]) is int and trusted["Version"] in {1, 2} and
            type(trusted["Members"]) is list and 4 <= len(trusted["Members"]) <= LIMIT,
            "invalid trusted manifest")
    canonical = (json.dumps(trusted, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")
    require(canonical == raw, "trusted manifest is not in generator wire form")
    header = {key: trusted[key] for key in IDS | {"Version"}}
    members = {}
    for item in trusted["Members"]:
        require(type(item) is dict and type(item.get("File")) is str and item["File"] not in members,
                "invalid manifest mapping")
        if windows_destination_names:
            require_windows_destination_leaf(item["File"])
        members[item["File"]] = item
    check_leaf(stage_name)
    parent, source_name = source.rsplit("/", 1)
    require(source_name not in ("", ".", "..") and stage_name != source_name, "use a distinct fresh sibling")
    rename = no_replace_renamer()
    with ExitStack() as stack:
        directory = protected_parent(stack, parent)
        parent_node = node(os.fstat(directory))
        stage = None
        destination_witnesses = {}
        source_dir = opened(stack, source_name, DIRECTORY, dir_fd=directory)
        source_node = node(os.fstat(source_dir))
        require(source_node[:2] != parent_node[:2], "source aliases stage parent")

        def begin(_):
            nonlocal stage
            require(node(os.fstat(protected_parent(stack, parent))) == parent_node and
                    node(os.stat(source_name, dir_fd=directory, follow_symlinks=False)) == source_node,
                    "source or destination parent changed")
            os.mkdir(stage_name, 0o700, dir_fd=directory)
            stage = opened(stack, stage_name, DIRECTORY, dir_fd=directory)
            info = os.fstat(stage)
            require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700 and
                    info.st_dev == parent_node[0] and (info.st_dev, info.st_ino) != source_node[:2],
                    "not a fresh private directory")
            os.fsync(directory)

        @contextmanager
        def destination(name):
            fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=stage)
            with os.fdopen(fd, "wb") as stream:
                yield stream
                stream.flush()
                os.fchmod(stream.fileno(), 0o400)
                os.fsync(stream.fileno())
                destination_witnesses[name] = identity(os.fstat(stream.fileno()))

        def check_names():
            require(node(os.fstat(protected_parent(stack, parent))) == parent_node and
                    node(os.stat(stage_name, dir_fd=directory, follow_symlinks=False)) == node(os.fstat(stage)),
                    "stage path changed")

        def check_contents(marker):
            verify_closed_set(stage, {*members, marker})
            for name, witness in destination_witnesses.items():
                is_marker = name == ".stage.incomplete"
                actual = identity(os.stat(marker if is_marker else name, dir_fd=stage, follow_symlinks=False))
                # Renaming the same marker may advance its ctime, but not its
                # file identity, link count, mode, size or modification time.
                require(actual[:-1] == witness[:-1] if is_marker and marker == "stage.json" else actual == witness,
                        "staged destination changed")

        data = generate(source, layout_hash, max_bytes=max_bytes, begin=begin, copy_member=destination,
                        expected_members=members, expected_header=header,
                        windows_destination_names=windows_destination_names)
        # Require the exact published generator wire form, not JSON value equality.
        copied = (json.dumps(data, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")
        require(copied == raw, "copied bytes do not match trusted manifest")
        require(node(os.stat(source_name, dir_fd=directory, follow_symlinks=False)) == source_node,
                "source path changed after copy")
        with destination(".stage.incomplete") as stream:
            require(stream.write(raw) == len(raw), "short manifest write")
        check_names()
        check_contents(".stage.incomplete")
        os.fsync(stage)
        # Atomic completion name; no replacement even if a competing name appeared.
        if rename(stage, b".stage.incomplete", stage, b"stage.json", 1) != 0:  # RENAME_NOREPLACE
            raise OSError(ctypes.get_errno(), "could not publish stage manifest without replacement")
        os.fchmod(stage, 0o500)
        os.fsync(stage)
        os.fsync(directory)
        check_names()
        check_contents("stage.json")
        return dict(OfflineStageCopied=True, ManifestSha256=manifest_hash, Members=len(data["Members"]),
                    WindowsDestinationLeafNamesVerified=windows_destination_names, StorageConsistencyVerified=False, ForwardMigrationEligible=False, WriterAuthorized=False)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("offline_export")
    cli.add_argument("fresh_sibling_name")
    cli.add_argument("expected_layout_sha256")
    cli.add_argument("expected_manifest_sha256", help="independent SHA-256 of generator stdout including newline")
    cli.add_argument("--max-logical-bytes", required=True, type=int)
    cli.add_argument("--windows-destination-names", action="store_true")
    cli.epilog = "Supply the exact generator stdout as stdin; pin its SHA-256 independently."
    args = cli.parse_args()
    try:
        result = copy_stage(args.offline_export, args.fresh_sibling_name, args.expected_layout_sha256,
                            args.expected_manifest_sha256, args.max_logical_bytes, sys.stdin.buffer.read(256 * 1024 + 1),
                            windows_destination_names=args.windows_destination_names)
        print(json.dumps(result, sort_keys=True))
    except (OSError, ValueError, TypeError, KeyError, AttributeError, RecursionError):
        print("Offline copy not confirmed; discard any stage created by this invocation. "
              "Do not delete a pre-existing destination. No migration or writer is authorized.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
