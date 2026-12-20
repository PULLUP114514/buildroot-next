"""Exercise drm_app_neo and the board's host formatting tools on sparse files only."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent


class FormatTest(unittest.TestCase):
    def test_format(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            source = Path(os.environ['DRM_SRC']).resolve() / 'src/system'
            text = (source / 'sd_format.c').read_text()
            for src, dst in [('/dev/mmcblk0', 'card'), ('/var/run/sd-formatting', 'guard'),
                             ('/var/run/sdmount.lock', 'lock'), ('/sd', 'volume'),
                             ('/proc/self/mountinfo', 'mountinfo')]:
                self.assertIn(src, text)
                text = text.replace(src, dst)
            self.assertNotIn('/dev/', text)
            (work / 'sd_format.c').write_text(text)
            env = dict(os.environ, FIXTURE=str(work / 'fixture.so'))
            cc = ['cc', '-Wall', '-Wextra', '-Werror']
            subprocess.run(cc + ['-fPIC', '-shared', HERE / 'diskseq_fixture.c',
                                 '-o', env['FIXTURE']], check=True)
            wrappers = ['access', 'stat', 'ioctl', 'mount', 'umount2', 'execv']
            subprocess.run(cc + ['-I', work, '-I', source, HERE / 'sd_probe.c',
                                 *['-Wl,--wrap=' + f for f in wrappers],
                                 '-o', work / 'probe'], check=True)
            for scenario in ('normal', 'p4', 'small', 'unknown', 'lock', 'confirm-swap',
                             'open-fdisk', 'after-fdisk', 'wait-swap', 'open-mkfs',
                             'after-mkfs', 'mount-swap'):
                with self.subTest(scenario=scenario):
                    folder = work / scenario
                    folder.mkdir()
                    (folder / 'mountinfo').touch()
                    (folder / 'fdisk').symlink_to(Path(os.environ['BUSYBOX']).resolve())
                    (folder / 'mkfs.vfat').symlink_to(Path(os.environ['MKFS_FAT']).resolve())
                    for name in ('card', 'cardp1', 'cardp4'):
                        with (folder / name).open('wb') as f:
                            f.truncate(128 * 1024 * 1024)
                    result = subprocess.run([work / 'probe', scenario], cwd=folder, env=env,
                                            text=True, capture_output=True, timeout=12)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    changed = [name for name in ('card', 'cardp1', 'cardp4')
                               if (folder / name).stat().st_blocks]
                    expected = {
                        'normal': ['card', 'cardp1'], 'p4': ['cardp4'],
                        'after-fdisk': ['card'], 'wait-swap': ['card'],
                        'open-mkfs': ['card'], 'after-mkfs': ['card', 'cardp1'],
                        'mount-swap': ['card', 'cardp1']
                    }.get(scenario, [])
                    self.assertEqual(changed, expected)
                    self.assertEqual((folder / 'volume/README.txt').exists(),
                                     scenario in ('normal', 'p4'))
                    print(scenario, 'writes=', changed)


if __name__ == '__main__':
    unittest.main()
