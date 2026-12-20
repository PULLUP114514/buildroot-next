"""Exercise EFS1 in a disposable Linux mount namespace, without a real card."""
import errno
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest


SOURCE = Path(__file__).resolve().parents[3] / "board/rhodesisland/epass-next/src/epnfiles.c"
FRAME = struct.Struct("<IHHIIQII")


@unittest.skipUnless(shutil.which("bwrap") and shutil.which("cc"), "requires bubblewrap and cc")
class UnmountedCard(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        binary = Path(tmp.name) / "epnfiles"
        # Exercise production volume discovery. The regular stdio entry
        # doesn't enable staging, whereas the BMC channel does.
        main = """
            #define main epnfiles_main
            #include "epnfiles.c"
            #undef main
            int main(int argc, char **argv) {
                staging_enabled = true;
                return epnfiles_main(argc, argv);
            }
        """
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", SOURCE.parent,
                        "-x", "c", "-", "-o", binary], input=main, text=True, check=True)
        # The service, shell and all fixtures see a private tmpfs root.
        self.command = ["bwrap", "--unshare-all", "--die-with-parent", "--tmpfs", "/",
                        "--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib",
                        "--symlink", "usr/lib64", "/lib64", "--proc", "/proc",
                        "--ro-bind", binary, "/epnfiles", "--chdir", "/"]

    def exercise(self, mounts):
        script = """
            mkdir -p /sd/assets/test /sdcard
            printf keep > /sd/file
            printf original > /sdcard/source
            ln -s /sd /alias
            ln -s /sd/file /link
            ln -s /sdcard /sd/redirect
            /epnfiles --stdio
            test "$(cat /sd/file)" = keep
            test "$(cat /sdcard/source)" = original
            test -d /sd/assets/test
            test -z "$(ls -A /.epass-upload)"
            test ! -e /sd/.epass-upload
            test ! -e /sd/created
            test ! -e /sdcard/created
        """
        with subprocess.Popen([*self.command, *mounts, "--", "/usr/bin/sh", "-ec", script],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as service:
            serial = 0

            def request(op, path, data=b"", count=0, expected=errno.ENODEV):
                nonlocal serial
                serial += 1
                path = path.encode()
                envelope = struct.pack("<II", 1, serial)
                frame = FRAME.pack(0x31534645, 1, op, serial, 0, 0, len(data) or count, len(path))
                raw = envelope + frame + path + data
                service.stdin.write(struct.pack("<I", len(raw)) + raw)
                service.stdin.flush()
                length, = struct.unpack("<I", service.stdout.read(4))
                reply = service.stdout.read(length)
                self.assertEqual(reply[:8], envelope)
                self.assertEqual(FRAME.unpack_from(reply, 8)[4], expected, (op, path, data))
                return reply[8 + FRAME.size:]

            try:
                request(1, "/sd")
                request(2, "/sd/file", count=4)
                request(3, "/sd/file", b"bad")
                request(4, "/sd/", count=256)
                request(5, "/sd/created")
                request(6, "/sd/file")
                request(7, "/sd/file", b"/sd/moved")
                request(7, "/sd/file", b"/sdcard/source")
                request(7, "/sdcard/source", b"/sd/file")
                request(7, "/sd/assets/test", b"/sd/assets/other")
                request(6, "/sd/assets/test")
                request(8, "/sd/file")
                request(11, "/sd/created")
                request(11, "/sd/.epass-upload-123")
                request(11, "/sd/missing/.epass-upload-456")
                request(6, "/sd")
                request(7, "/sdcard", b"/sd")
                request(7, "/sd/", b"/elsewhere")
                request(2, "/link", count=4)
                request(5, "/alias/created")
                request(5, "//sd/redirect/created")
                request(5, "/./sd/redirect/created")
                request(5, "/sd/../sdcard/created", expected=errno.EINVAL)
                request(1, "/.epass-upload", expected=errno.ENOENT)
                request(5, "/sdcard/control", expected=0)
                request(3, "/sdcard/control/a", b"test", expected=0)
                request(7, "/sdcard/control/a", b"/sdcard/control/b", expected=0)
                self.assertEqual(request(2, "/sdcard/control/b", count=4, expected=0), b"test")
                request(6, "/sdcard/control/b", expected=0)
                # Replace the parent between blocks. Only cancellation may
                # still operate on the old, descriptor-pinned upload.
                stage = "/sdcard/control/.epass-upload-456"
                request(11, stage, expected=0)
                request(3, stage, b"ok", expected=0)
                request(7, "/sdcard/control", b"/sdcard/old", expected=0)
                request(5, "/sdcard/control", expected=0)
                request(1, stage, expected=errno.ESTALE)
                request(2, stage, count=2, expected=errno.ESTALE)
                request(3, stage, b"bad", expected=errno.ESTALE)
                request(8, stage, expected=errno.ESTALE)
                request(7, stage, b"/sdcard/control/final", expected=errno.ESTALE)
                request(6, stage, expected=0)
                request(6, "/sdcard/control", expected=0)
                request(6, "/sdcard/old", expected=0)
            finally:
                service.stdin.close()
            self.assertEqual(service.wait(timeout=5), 0)

    def test_uncovered_directory(self):
        self.exercise([])

    def test_unrelated_mount(self):
        self.exercise(["--tmpfs", "/sd"])


if __name__ == "__main__":
    unittest.main()
