"""Run epass-layout on disposable data with BusyBox and no system-wide sync."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1]
ROOT = BOARD.parents[2]
LAYOUT = (BOARD / 'overlay/usr/sbin/epass-layout').read_text()


class LayoutTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.base = Path(work.name)
        self.data = self.base / 'data'
        self.data.mkdir()

    def boot(self, version='1', success=True):
        result = subprocess.run(
            ['busybox', 'sh', '-s', '--', str(self.data), version * 64, '../rom'],
            input=re.sub(r'(?m)^( *)sync$', r'\1:', LAYOUT), text=True,
            cwd=self.base, timeout=10)
        self.assertEqual(result.returncode == 0, success)

    def test_reset(self):
        # DRM_SRC must point to a patched application source tree.
        source = Path(os.environ['DRM_SRC']).resolve() / 'src/system'
        probe = self.base / 'reset'
        subprocess.run(['cc', '-Wall', '-Werror', '-I', source,
                        BOARD / 'tests/reset_probe.c', source / 'factory_reset.c',
                        '-Wl,--wrap=fsync,--wrap=rename,--wrap=close', '-o', probe],
                       check=True)
        marker = self.data / 'system/current/upper/.factory_reset'
        file = self.data / 'persist/home/after-request'
        outside = self.base / 'external'
        outside.write_text('external')
        for fault in ('none', 'fsync', 'close', 'rename', 'success'):
            with self.subTest(fault=fault):
                self.boot()
                if fault != 'none':
                    subprocess.run([probe, marker, fault], check=True)
                self.assertEqual(list(marker.parent.iterdir()),
                                 [marker] if fault == 'success' else [])
                file.write_text('new')
                self.boot()
                self.assertEqual(file.exists(), fault != 'success')
                self.assertFalse((self.data / '.resetting').exists())
                file.write_text('later')
                self.boot()
                self.assertEqual(file.read_text(), 'later')
                self.assertEqual(outside.read_text(), 'external')


if __name__ == '__main__':
    unittest.main()
