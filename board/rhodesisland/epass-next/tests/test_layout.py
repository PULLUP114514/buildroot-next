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

    def test_merge(self):
        paths = [('root', 'home'), ('assets', 'assets'), ('dispimg', 'dispimg')]
        for old, new in paths:
            src = self.data / 'upper' / old
            dst = self.data / 'persist' / new
            for directory in (src, dst):
                (directory / '.config/sub dir').mkdir(parents=True)
            (src / '.config/sub dir/new file').write_text(old)
            (src / 'conflict').write_text('old')
            (dst / 'conflict').write_text('new')
            (dst / 'link').symlink_to(self.base)
            (src / 'link').mkdir()
            (src / 'link/escape').touch()
        (self.data / 'upper/root/app_720').touch()
        self.boot()
        self.boot()
        self.assertFalse((self.base / 'escape').exists())
        self.assertFalse((self.data / 'persist/home/app_720').exists())
        for old, new in paths:
            dst = self.data / 'persist' / new
            retired = self.data / 'system/retired/legacy/upper' / old
            self.assertEqual((dst / '.config/sub dir/new file').read_text(), old)
            self.assertEqual((dst / 'conflict').read_text(), 'new')
            self.assertEqual((retired / 'conflict').read_text(), 'old')
            self.assertTrue((retired / 'link/escape').exists())

    def test_migration(self):
        for old, new in [('root', 'home'), ('assets', 'assets'), ('dispimg', 'dispimg')]:
            src = self.data / 'upper' / old
            src.mkdir(parents=True)
            (src / 'personal').write_text(old)
            if old != 'root':
                (self.data / 'persist' / new).mkdir(parents=True)
        self.boot()
        self.boot()
        for old, new in [('root', 'home'), ('assets', 'assets'), ('dispimg', 'dispimg')]:
            self.assertEqual((self.data / 'persist' / new / 'personal').read_text(), old)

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
