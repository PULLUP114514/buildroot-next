"""Test merged mount points using BusyBox. Optional real mounts run inside unshare."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest


PREINIT = (Path(__file__).resolve().parents[1] / 'overlay/preinit').read_text()


class PreinitTest(unittest.TestCase):
    def run_case(self, mode):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            for d in ('lower', 'upper', 'work', 'merged'):
                (root / d).mkdir()
            for d in ('rom', 'dev', 'proc', 'overlay', 'root', 'assets', 'dispimg', 'app'):
                (root / 'lower' / d).mkdir()
            for d in ('home', 'apps', 'assets', 'dispimg'):
                folder = root / 'persist' / d
                folder.mkdir(parents=True)
                (folder / 'value').write_text(d)
            if mode == 'alias':
                (root / 'upper/dispimg').symlink_to('assets')
            startup = PREINIT[PREINIT.index('for d in rom'):PREINIT.index('pivot_root .')]
            binds = PREINIT[PREINIT.index('for pair in home'):PREINIT.index('exec /sbin/init')]
            binds = binds.replace('"/overlay/persist/', '"../persist/').replace('"/${pair', '"./${pair')
            self.assertNotIn('"/', binds)
            if os.environ.get('TEST_OVERLAY') == '1':
                command = ['unshare', '-Urnm', '--propagation', 'private', 'busybox', 'sh', '-s']
                setup = '''
mount -t overlay overlay -o lowerdir=lower,upperdir=upper,workdir=work merged || exit 2
bind() { command mount -o bind "$1" "$2"; }
'''
            else:
                command = ['busybox', 'sh', '-s']
                setup = '''
cp -a lower/. merged/ || exit 2
if [ "$mode" = alias ]; then
    rmdir merged/dispimg && ln -s assets merged/dispimg || exit 2
fi
bind() { rmdir "$2" && ln -s "$1" "$2"; }
'''
            script = 'mode=' + mode + '\n' + setup + '''
die() { echo "failed: $*"; exit 1; }
mount() {
    echo "bind $3 $4"
    if [ "$4" = ./dispimg ]; then
        [ "$mode" != reject ] || return 1
        if [ "$mode" = wrong ]; then bind ../persist/assets "$4"; return; fi
    fi
    bind "$3" "$4"
}
cd merged || exit 2
''' + startup + binds + '''
echo "init $(cat assets/value) $(cat dispimg/value)"
'''
            result = subprocess.run(command, input=script, cwd=root, text=True,
                                    stdout=subprocess.PIPE, timeout=10)
            self.assertEqual((root / 'persist/assets/value').read_text(), 'assets')
            if mode == 'normal':
                self.assertEqual(result.returncode, 0, result.stdout)
                self.assertIn('init assets dispimg', result.stdout)
            else:
                self.assertEqual(result.returncode, 1, result.stdout)
                self.assertNotIn('init ', result.stdout)
                self.assertIn({'alias': 'invalid mount point /dispimg',
                               'reject': 'failed: bind dispimg',
                               'wrong': 'wrong bind dispimg'}[mode], result.stdout)
                if mode == 'alias':
                    self.assertNotIn('bind ', result.stdout)

    def test_mounts(self):
        for mode in ('normal', 'alias', 'reject', 'wrong'):
            with self.subTest(mode=mode):
                self.run_case(mode)


if __name__ == '__main__':
    unittest.main()
