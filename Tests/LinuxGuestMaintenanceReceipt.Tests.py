#!/usr/bin/env python3
"""Exercise the exact embedded worker receipt routine, not the worker."""
import os
from pathlib import Path
import re
import tempfile
import unittest
from unittest import mock

root = Path(__file__).resolve().parents[1]
source = (root / 'GuestTool/GuestPackageLinux.h').read_text()
definition = re.search(r"^def publish_result\(.*?(?=^result = 'Failed')", source, re.S | re.M)[0]
scope = dict(os=os, Path=Path, tempfile=tempfile, trusted=lambda path: path)
exec(definition, scope)
publish = scope['publish_result']


class GuestReceipt(unittest.TestCase):
    def test_exact_markers_result_and_directories_are_synced(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "operation"
            work.mkdir()
            for name in ("owner", "receipt-v1"):
                (work / name).write_text("marker")
            original = os.fsync
            order = []
            def fsync(fd):
                order.append(Path(os.readlink(f'/proc/self/fd/{fd}')).name)
                return original(fd)
            with mock.patch.object(os, 'fsync', fsync):
                publish(work, 'Success')
            self.assertEqual(order[:2], ["owner", "receipt-v1"])
            self.assertTrue(order[2].startswith('.result-'))
            self.assertEqual(order[3:], ["operation", Path(directory).name])
            self.assertEqual((work / 'result.txt').read_bytes(), b'Success')
            self.assertFalse(list(work.glob('.result-*')))

    def test_failed_temp_sync_does_not_replace_prior_result(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for name in ("owner", "receipt-v1", "result.txt"):
                (work / name).write_text("previous")
            original = os.fsync
            def fsync(fd):
                if Path(os.readlink(f'/proc/self/fd/{fd}')).name.startswith('.result-'):
                    raise OSError("fixture writeback error")
                return original(fd)
            with mock.patch.object(os, 'fsync', fsync), self.assertRaises(OSError):
                publish(work, 'Failed')
            self.assertEqual((work / 'result.txt').read_text(), 'previous')
            self.assertFalse(list(work.glob('.result-*')))

    def test_worker_publishes_exact_result_before_payload_cleanup(self):
        final = source.split("result = 'Success'\nfinally:", 1)[1].split(')PY";', 1)[0]
        self.assertLess(final.index('publish_result(work, result)'), final.index('shutil.rmtree'))
        self.assertLess(final.index('publish_result(work, result)'), final.index('item.unlink()'))


if __name__ == '__main__':
    unittest.main()
