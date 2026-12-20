"""BusyBox app and USB supervisor integration in a disposable filesystem."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


SCRIPTS = Path(__file__).resolve().parents[1] / 'overlay/etc/init.d'


class SupervisorTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.base = Path(work.name)
        for path in ('home/.epass', 'live/drm_app', 'bin', 'run'):
            (self.base / path).mkdir(parents=True)
        self.app = self.base / 'live/drm_app/app_720'
        for name in ('initialized', 'DSI'):
            (self.base / name).touch()
        self.command('bin/operators', 'exit "$CATALOG"')
        self.command('bin/usbaioctl', '''
echo "$*" >> "$BASE/requests"
[ -f "$BASE/ready" ] || exit 1
touch "$BASE/accepted"
''')
        self.command('bin/daemon', '''
echo started >> "$BASE/daemon"
sleep 0.05
touch "$BASE/ready"
for i in $(seq 1 200); do
    [ -f "$BASE/accepted" ] && break
    sleep 0.01
done
kill -TERM "$PPID"
''')
        self.command('bin/pidof', '[ "$1" = "$VISIBLE" ]')
        self.command('bin/sleep', '''
echo "$1" >> "$BASE/sleeps"
exec /bin/sleep 0.02
''')
        self.command('bin/sdmount', 'echo "$*" >> "$BASE/mounts"')
        self.env = dict(os.environ, BASE=str(self.base), CATALOG='0', VISIBLE='',
                        PATH=str(self.base / 'bin') + ':' + os.environ['PATH'])

    def command(self, name, text):
        f = self.base / name
        f.write_text('#!/bin/sh\n' + text + '\n')
        f.chmod(0o755)

    def supervisor(self, name):
        text = (SCRIPTS / name).read_text()
        for src, dst in {
            '/run/epass-packages/initialized': 'initialized',
            '/run/epass-packages/live': 'live', '/dev/kmsg': 'log',
            '/dev/mmcblk0': 'no-sd', '/sys/class/drm/card*-DSI-1': 'DSI',
            '/usr/bin/epass-operators': 'bin/operators',
            '/usr/sbin/sdmount': 'bin/sdmount',
            '/usr/sbin/usb_aio_handler': 'bin/daemon', '/root': 'home',
            '/var/run': 'run', '/run/epass-': 'run/epass-',
            'pidof ': 'bin/pidof ', 'sleep ': 'bin/sleep '
        }.items():
            text = text.replace(src, str(self.base / dst))
        f = self.base / name
        f.write_text(text)
        proc = subprocess.Popen(['busybox', 'sh', f, 'supervise'], cwd=self.base, env=self.env)
        self.addCleanup(proc.kill)
        return proc

    def rescue(self):
        with self.supervisor('S99usbaio') as usb, self.supervisor('S01app') as app:
            try:
                self.assertEqual(app.wait(timeout=4), 1)
                self.assertEqual(usb.wait(timeout=4), 0)
            finally:
                for proc in (usb, app):
                    if proc.poll() is None:
                        proc.kill()
        self.assertTrue((self.base / 'accepted').exists())
        self.assertEqual((self.base / 'daemon').read_text(), 'started\n')
        requests = (self.base / 'requests').read_text().splitlines()
        self.assertGreater(len(requests), 1)
        self.assertEqual(set(requests), {'select mtp'})

    def test_restart(self):
        for codes, delays in [('0', 0), ('1 1 1 0', 3), ('255 0', 1)]:
            with self.subTest(codes=codes):
                sleeps = self.base / 'sleeps'
                sleeps.write_text('')
                (self.base / 'codes').write_text('\n'.join(codes.split()) + '\n')
                self.command('live/drm_app/app_720', """
code=$(head -n 1 "$BASE/codes")
sed -i 1d "$BASE/codes"
exit "$code"
""")
                app = self.supervisor('S01app')
                self.assertEqual(app.wait(timeout=4), 0)
                self.assertEqual(sleeps.read_text().splitlines(), ['2'] * delays)
                self.assertFalse((self.base / 'mounts').exists())
                self.assertEqual((self.base / 'codes').read_text(), '')

    def test_missing(self):
        self.rescue()

    def test_catalog_failure(self):
        self.command('live/drm_app/app_720', 'exit 0')
        self.env['CATALOG'] = '1'
        self.rescue()

    def test_unavailable(self):
        with self.supervisor('S01app') as app:
            self.assertEqual(app.wait(timeout=4), 1)
        self.assertEqual(len((self.base / 'requests').read_text().splitlines()), 15)
        self.assertIn('MTP rescue unavailable', (self.base / 'log').read_text())

    def test_normal_usb(self):
        (self.base / 'accepted').touch()
        for visible in ('app_720', 'quick_start'):
            self.env['VISIBLE'] = visible
            usb = self.supervisor('S99usbaio')
            self.assertEqual(usb.wait(timeout=4), 0)
        self.assertEqual((self.base / 'sleeps').read_text().splitlines().count('3'), 2)
        self.assertFalse((self.base / 'requests').exists())


if __name__ == '__main__':
    unittest.main()
