"""Synthetic ordinary Linux CLI regression tests; no native HCS or devices."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent / "Tools"
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOOLS))
import CopyMigrationStage as copier


def run(script, *args, data=None):
    return subprocess.run([sys.executable, str(TOOLS / script), *map(str, args)],
                          input=data, capture_output=True, check=False, timeout=5)


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


class CopyTests(unittest.TestCase):
    def setUp(self):
        context = tempfile.TemporaryDirectory()
        self.addCleanup(context.cleanup)
        self.parent = Path(context.name)
        self.source = self.parent / "source"
        self.source.mkdir(mode=0o700)
        self.stage = self.parent / "stage"
        self.layout = {key: str(uuid.uuid4()) for key in
                       ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId")}
        self.layout.update(Version=1, Members=[])
        for index, role in enumerate(("Configuration", "Vmgs", "RuntimeState", "Scsi")):
            row = dict(Role=role, SourceFile=f"in{index}", File=f"out{index}")
            if role == "Scsi":
                row.update(ControllerId=str(uuid.uuid4()), Lun=0, Depth=0)
            self.layout["Members"].append(row)
            (self.source / row["SourceFile"]).write_bytes(b"fixture")
        layout = json.dumps(self.layout).encode()
        (self.source / "source-layout.json").write_bytes(layout)
        self.layout_hash = sha(layout)
        receipt = run("GenerateMigrationStageManifest.py", self.source, self.layout_hash)
        self.assertEqual(receipt.returncode, 0, receipt.stderr)
        self.raw = receipt.stdout

    def copy(self, *, raw=None, pin=None, layout=None, limit=28, name="stage"):
        if raw is None:
            raw = self.raw
        return run("CopyMigrationStage.py", self.source, name, layout or self.layout_hash,
                   pin or sha(raw), "--max-logical-bytes", limit, data=raw)

    def test_roundtrip_and_modes(self):
        result = self.copy()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(json.loads(result.stdout)["WriterAuthorized"])
        self.assertEqual((self.stage / "stage.json").read_bytes(), self.raw)
        self.assertEqual(self.stage.stat().st_mode & 0o777, 0o500)
        self.addCleanup(self.stage.chmod, 0o700)
        self.assertEqual((self.stage / "out0").stat().st_mode & 0o777, 0o400)
        receipt = run("VerifyMigrationStage.py", self.stage, sha(self.raw))
        self.assertEqual(receipt.returncode, 0, receipt.stderr)
        self.assertTrue(json.loads(receipt.stdout)["OfflineBytesVerified"])

    def test_mismatch_leaves_disposable_without_marker(self):
        (self.source / "in0").write_bytes(b"altered")
        self.assertNotEqual(self.copy().returncode, 0)
        self.assertTrue(self.stage.is_dir())
        self.assertFalse((self.stage / "stage.json").exists())

    def test_over_budget_has_no_stage(self):
        self.assertNotEqual(self.copy(limit=27).returncode, 0)
        self.assertFalse(self.stage.exists())

    def test_preexisting_is_not_modified(self):
        self.stage.mkdir()
        (self.stage / "stage.json").write_bytes(b"old")
        self.assertNotEqual(self.copy().returncode, 0)
        self.assertEqual(list(self.stage.iterdir()), [self.stage / "stage.json"])
        self.assertEqual((self.stage / "stage.json").read_bytes(), b"old")

    def test_hardlinks_symlinks_and_fifos_refused_without_open_for_io(self):
        member = self.source / "in0"
        other = self.parent / "other"
        for style in ("hard", "sym", "fifo"):
            with self.subTest(style=style):
                member.unlink()
                if style == "hard":
                    other.write_bytes(b"fixture")
                    os.link(other, member)
                elif style == "sym":
                    member.symlink_to(other)
                else:
                    os.mkfifo(member)
                self.assertNotEqual(self.copy().returncode, 0)
                self.assertFalse(self.stage.exists())

    def test_destination_symlink_and_traversal(self):
        self.stage.symlink_to(self.source, target_is_directory=True)
        before = set(self.source.iterdir())
        for name in ("stage", "source", "../evil", "source/out"):
            with self.subTest(name=name):
                self.assertNotEqual(self.copy(name=name).returncode, 0)
        self.assertEqual(set(self.source.iterdir()), before)

    def test_untrusted_layout_and_manifest_do_not_create_stage(self):
        for argument in (dict(pin="0"*64), dict(layout="0"*64)):
            self.assertNotEqual(self.copy(**argument).returncode, 0)
            self.assertFalse(self.stage.exists())

    def test_trusted_manifest_metadata_mismatch_does_not_create_stage(self):
        original = json.loads(self.raw)
        mutations = [(None, key, str(uuid.uuid4())) for key in
                     ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId")]
        mutations += [(None, "Version", 2), (None, "Version", True), (None, "Unexpected", 1),
                      (0, "Role", "Vmgs"), (3, "ControllerId", str(uuid.uuid4())),
                      (3, "Lun", False), (3, "Depth", 1), (3, "ControllerKind", "HcsSymbolic")]
        for index, field, replacement in mutations:
            with self.subTest(index=index, field=field, value=replacement):
                data = json.loads(self.raw)
                row = data if index is None else data["Members"][index]
                row[field] = replacement
                raw = (json.dumps(data, sort_keys=True, separators=(",", ":")) + "\n").encode()
                result = self.copy(raw=raw)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertFalse(result.stdout)
                self.assertFalse(self.stage.exists())
        reordered = dict(original, Members=list(reversed(original["Members"])))
        raw = (json.dumps(reordered, sort_keys=True, separators=(",", ":")) + "\n").encode()
        result = self.copy(raw=raw)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertFalse(result.stdout)
        self.assertFalse(self.stage.exists())
        noncanonical = json.dumps(original, indent=2).encode()
        result = self.copy(raw=noncanonical)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertFalse(result.stdout)
        self.assertFalse(self.stage.exists())

    def test_atomic_marker_does_not_overwrite_competing_file(self):
        native_rename = copier.no_replace_renamer()

        def inject(srcfd, src, dstfd, dst, flags):
            with (self.stage / "stage.json").open("xb") as competing:
                competing.write(b"competing marker")
            return native_rename(srcfd, src, dstfd, dst, flags)

        with patch.object(copier, "no_replace_renamer", return_value=inject):
            with self.assertRaises(OSError):
                copier.copy_stage(str(self.source), "stage", self.layout_hash,
                                  sha(self.raw), 28, self.raw)
        self.assertEqual((self.stage / "stage.json").read_bytes(), b"competing marker")
        self.assertNotEqual(run("VerifyMigrationStage.py", self.stage, sha(self.raw)).returncode, 0)

    def test_source_inode_replacement_after_copy_denies_publication(self):
        original = copier.generate

        def inject(*args, **kwargs):
            original_copy = kwargs["copy_member"]

            def destination(name):
                if name == "out1":
                    member = self.source / "in0"
                    member.rename(self.source / "old")
                    member.write_bytes(b"fixture")
                return original_copy(name)

            kwargs["copy_member"] = destination
            return original(*args, **kwargs)

        with patch.object(copier, "generate", side_effect=inject):
            with self.assertRaises(ValueError):
                copier.copy_stage(str(self.source), "stage", self.layout_hash,
                                  sha(self.raw), 28, self.raw)
        self.assertFalse((self.stage / "stage.json").exists())

    def test_destination_checked_before_marker_publication(self):
        original = copier.verify_closed_set
        for kind in ("extra", "replacement"):
            with self.subTest(kind=kind):
                stage = self.parent / kind
                def inject(directory, names):
                    if ".stage.incomplete" in names:
                        if kind == "extra":
                            (stage / "unlisted").write_bytes(b"fixture")
                        else:
                            target = stage / "out0"
                            target.unlink()
                            target.write_bytes(b"fixture")
                            target.chmod(0o400)
                    original(directory, names)
                with patch.object(copier, "verify_closed_set", side_effect=inject):
                    with self.assertRaises(ValueError):
                        copier.copy_stage(str(self.source), kind, self.layout_hash,
                                          sha(self.raw), 28, self.raw)
                self.assertFalse((stage / "stage.json").exists())

    def test_nonprivate_parent_refused(self):
        self.parent.chmod(0o755)
        self.assertNotEqual(self.copy().returncode, 0)
        self.assertFalse(self.stage.exists())


if __name__ == "__main__":
    unittest.main()
