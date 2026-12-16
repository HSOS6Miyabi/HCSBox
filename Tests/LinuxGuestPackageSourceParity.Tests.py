#!/usr/bin/env python3
"""Verify exact source copies in a Linux package without executing its contents.

With --verify SOURCE PACKAGE, the caller must provide a pinned source checkout
and extracted package. Without arguments this runs isolated synthetic fixtures.
"""
import argparse
import hashlib
import re
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

COPIES = {
    'InstallLinuxGuestPackage.sh': 'GuestTool/InstallLinuxGuestPackage.sh',
    'UninstallLinuxGuestPackage.sh': 'GuestTool/UninstallLinuxGuestPackage.sh',
    'GuestGpuEnvironmentCompatibility.sh': 'GuestTool/GuestGpuEnvironmentCompatibility.sh',
    'nanabox-guest-service.sh': 'GuestTool/nanabox-guest-service.sh',
    'License.md': 'License.md',
    'GuestFilesystemThirdPartyNotices.md': 'Documents/GuestFilesystemThirdPartyNotices.md',
    'LinuxGuestCompatibility.md': 'Documents/LinuxGuestCompatibility.md',
    'LinuxGuestLifecycle.md': 'Documents/LinuxGuestLifecycle.md',
    'GpuGuestDeployment.md': 'Documents/GpuGuestDeployment.md',
    'LinuxGuestInstallation.example.json': 'Documents/LinuxGuestInstallation.example.json',
}


def digest(path):
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError(f'Expected an ordinary file: {path}')
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(65536), b''):
            result.update(block)
    return result.hexdigest()


def verify(source, package):
    if not stat.S_ISDIR(source.lstat().st_mode) or not stat.S_ISDIR(package.lstat().st_mode):
        raise ValueError('Expected ordinary source and package directories')
    builder = (source / 'GuestTool/BuildLinuxGuestPackage.sh').read_text()
    recipe = {}
    for match in re.finditer(r'^cp "\$(source_dir|repository)/([^"]+)" "\$output/([^"]+)"$', builder, re.M):
        origin, path, member = match.groups()
        if member in recipe:
            raise ValueError(f'Duplicate source copy: {member}')
        recipe[member] = ('GuestTool/' if origin == 'source_dir' else '') + path
    if recipe != COPIES:
        raise ValueError('Package copy list differs from the audited build recipe')
    mismatches = [name for name, original in COPIES.items()
                  if digest(source / original) != digest(package / name)]
    if mismatches:
        raise ValueError('Packaged content differs from pinned source: ' + ', '.join(mismatches))
    return len(COPIES)


class SourceParity(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.source = Path(scratch.name) / 'src'
        self.package = Path(scratch.name) / 'package'
        self.package.mkdir()
        (self.source / 'GuestTool').mkdir(parents=True)
        recipe = Path(__file__).resolve().parents[1] / 'GuestTool/BuildLinuxGuestPackage.sh'
        self.builder = self.source / 'GuestTool/BuildLinuxGuestPackage.sh'
        self.builder.write_bytes(recipe.read_bytes())
        for member, original in COPIES.items():
            source = self.source / original
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(member.encode())
            (self.package / member).write_bytes(source.read_bytes())

    def test_all_copied_files_match(self):
        self.assertEqual(verify(self.source, self.package), 10)

    def test_cli_distinguishes_source_parity_from_binary_evidence(self):
        cmd = [sys.executable, __file__, '--verify', str(self.source), str(self.package)]
        result = subprocess.run(cmd, capture_output=True, text=True, check=True)
        self.assertIn('compiled binaries not checked', result.stdout)
        (self.package / 'InstallLinuxGuestPackage.sh').unlink()
        result = subprocess.run(cmd, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('InstallLinuxGuestPackage.sh', result.stderr)

    def test_stale_installer_and_changed_document_are_reported(self):
        for name in ('InstallLinuxGuestPackage.sh', 'LinuxGuestLifecycle.md'):
            (self.package / name).write_bytes(b'stale output')
        with self.assertRaisesRegex(ValueError, 'InstallLinuxGuestPackage.sh.*LinuxGuestLifecycle.md'):
            verify(self.source, self.package)

    def test_link_does_not_stand_in_for_installer(self):
        packaged = self.package / 'UninstallLinuxGuestPackage.sh'
        packaged.unlink()
        packaged.symlink_to(self.source / COPIES[packaged.name])
        with self.assertRaisesRegex(ValueError, 'ordinary file'):
            verify(self.source, self.package)

    def test_new_recipe_copy_cannot_silently_skip_verification(self):
        with self.builder.open('a') as script:
            script.write('cp "$source_dir/extra.sh" "$output/extra.sh"\n')
        with self.assertRaisesRegex(ValueError, 'copy list differs'):
            verify(self.source, self.package)


if __name__ == '__main__':
    if '--verify' in sys.argv:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument('--verify', type=Path, nargs=2, metavar=('SOURCE', 'PACKAGE'), required=True)
        args = parser.parse_args()
        try:
            print(f'{verify(*args.verify)} copied files match the supplied source checkout; compiled binaries not checked')
        except (ValueError, OSError) as error:
            parser.exit(1, str(error) + '\n')
    else:
        unittest.main()
