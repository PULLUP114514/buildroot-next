"""DI-01. Exercise the native file server with a per-volume free-space limit."""
import errno
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2] / "board/rhodesisland/epass-next/src"
FRAME = struct.Struct("<IHHIIQII")
RESERVE = 5 << 20
BLE, HTTP = 1948, 7168
TEMP = "dispimg/.epass-upload-123"
KEEP = b"old image"


class DisplayImageQuota(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.photos = self.root / "dispimg"
        self.photos.mkdir()
        (self.photos / "old.jpg").write_bytes(KEEP)
        self.stage = self.root / ".epass-upload"
        binary = self.root / "epnfiles"
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c11", "-Wall", "-Wextra",
                        "-Werror", "-I", SOURCE, '-DEPASS_TEST_VOLUME="."',
                        '-DEPASS_ASSETS_PATH="dispimg"', f'-DEPASS_DISPIMG_PATH="{self.photos}"',
                        HERE / "dispimg_quota.c", "-o", binary], check=True)
        self.service = subprocess.Popen([*shlex.split(os.environ.get("RUNNER", "")), binary, "--stdio"],
                                        cwd=self.root, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.serial = 0

    def tearDown(self):
        self.service.stdin.close()
        self.assertEqual(self.service.wait(timeout=5), 0)
        self.service.stdout.close()
        self.assertEqual((self.photos / "old.jpg").read_bytes(), KEEP)
        self.assertEqual(list(self.stage.glob("*")), [])

    def quota(self, free, block=1, metadata=0):
        old = (len(KEEP) + block - 1) // block * block
        (self.root / "quota").write_text(f"{free + old} {block} {metadata}")

    def request(self, op, path=TEMP, data=b"", offset=0, count=0, error=0):
        self.serial += 1
        envelope = struct.pack("<II", 1, self.serial)
        frame = FRAME.pack(0x31534645, 1, op, self.serial, 0, offset, len(data) or count, len(path))
        packet = envelope + frame + path.encode() + data
        self.service.stdin.write(struct.pack("<I", len(packet)) + packet)
        self.service.stdin.flush()
        length, = struct.unpack("<I", self.service.stdout.read(4))
        reply = self.service.stdout.read(length)
        self.assertEqual(reply[:8], envelope)
        self.assertEqual(FRAME.unpack_from(reply, 8)[4], error, (op, path, offset))
        return reply[8 + FRAME.size:]

    def available(self):
        return json.loads(self.request(14, "/"))["nand"]["availableBytes"]

    def upload(self, name, size, limit):
        target = f"dispimg/{name}"
        body = (bytes(range(256)) * (size // 256 + 1))[:size]
        step = limit - FRAME.size - len(TEMP)
        self.request(11)
        for start in range(0, size, step):
            self.request(3, data=body[start:start + step], offset=start)
            self.assertGreaterEqual(self.available(), RESERVE)
        for start in range(0, size, step):
            self.assertEqual(self.request(2, offset=start, count=step), body[start:start + step])
        self.request(7, data=target.encode())
        self.assertEqual((self.root / target).read_bytes(), body)

    def test_guarded_file_manager_checks_both_bind_and_commit(self):
        target = b"dispimg/old.jpg"
        self.quota(RESERVE)
        self.request(20, data=target, error=errno.ENOSPC)
        self.quota(RESERVE + 8)
        self.request(20, data=target)
        self.request(3, data=b"PUT")
        self.quota(RESERVE)
        self.request(21, error=errno.ENOSPC)
        self.assertEqual(list(self.stage.iterdir()), [])
        self.request(22, error=errno.ENOENT)
        self.quota(RESERVE + 2)
        self.request(20, data=target)
        self.request(3, data=b"PUT", error=errno.ENOSPC)
        self.request(21, error=errno.ENOENT)
        self.assertEqual((self.photos / "old.jpg").read_bytes(), KEEP)

    def test_baseline_insufficient_even_when_the_image_itself_fits(self):
        for size in (65535, 65536, 65537):
            for free in (size - 1, size, 2 * size + 256, RESERVE):
                self.quota(free)
                self.request(11, error=errno.ENOSPC)
                self.assertEqual(self.available(), free)
        self.assertFalse(self.stage.exists())

    def test_ble_and_http_repeated_uploads_hit_the_floor(self):
        for size, limit in ((65535, BLE), (65536, BLE), (65537, HTTP), (65535, HTTP)):
            with self.subTest(size=size, frame=limit):
                self.quota(RESERVE + 2 * size + 256)
                for name in ("a.jpg", "b.jpg"):
                    self.upload(name, size, limit)
                self.assertEqual(self.available(), RESERVE + 256)
                self.request(11)
                self.request(3, data=b"x" * 256)
                self.assertEqual(self.available(), RESERVE)
                self.request(3, data=b"x", offset=256, error=errno.ENOSPC)
                self.request(3, data=b"late", offset=257, error=errno.ENOENT)
                self.assertEqual(self.available(), RESERVE + 256)
                self.assertEqual(sorted(p.name for p in self.photos.iterdir()), ["a.jpg", "b.jpg", "old.jpg"])
                for name in ("a.jpg", "b.jpg"):
                    self.request(6, f"dispimg/{name}")

    def test_block_rounding_including_partial_last_block(self):
        for size, limit in ((65536, BLE), (65537, HTTP)):
            self.quota(RESERVE + (size + 4095) // 4096 * 4096, block=4096)
            self.upload("a.jpg", size, limit)
            self.assertEqual(self.available(), RESERVE)
            self.request(6, "dispimg/a.jpg")
        self.quota(RESERVE + 4096, block=4096)
        self.request(11)
        self.request(3, data=b"x" * 4097, error=errno.ENOSPC)

    def test_competing_writes_and_sync_overhead_discard_stage(self):
        for where in ("write", "sync", "rename"):
            with self.subTest(where=where):
                self.quota(RESERVE + 1000)
                self.request(11)
                if where == "sync":
                    self.quota(RESERVE + 20, metadata=1)
                    self.request(3, data=b"x" * 20, error=errno.ENOSPC)
                else:
                    self.request(3, data=b"x" * 20)
                    self.quota(RESERVE + 19)
                    if where == "write":
                        self.request(3, data=b"x", offset=20, error=errno.ENOSPC)
                    else:
                        self.request(7, data=b"dispimg/old.jpg", error=errno.ENOSPC)
                self.assertEqual(list(self.stage.iterdir()), [])
                self.assertGreaterEqual(self.available(), RESERVE)

    def test_low_space_aliases_direct_write_and_truncate(self):
        (self.root / "alias").symlink_to(self.photos)
        self.quota(RESERVE - 1)
        self.request(11, "alias/.epass-upload-abc", error=errno.ENOSPC)
        self.request(3, "./dispimg//a.jpg", b"x", error=errno.ENOSPC)
        self.request(8, "alias/old.jpg", offset=123, error=errno.ENOSPC)
        self.assertFalse((self.photos / "a.jpg").exists())
        (self.photos / "shrink.jpg").write_bytes(b"keep")
        self.request(8, "dispimg/shrink.jpg", offset=2)
        self.assertEqual((self.photos / "shrink.jpg").read_bytes(), b"ke")
        self.request(6, "dispimg/shrink.jpg")
        (self.root / "dispimg2").mkdir()
        self.request(3, "dispimg2/other", b"x")
        self.request(7, "dispimg2/other", b"alias/old.jpg", error=errno.ENOSPC)
        self.request(6, "dispimg2/other")
        self.quota(RESERVE + 1)
        self.request(11)
        self.request(8, offset=2**63 - 1, error=errno.ENOSPC)

    def test_invalid_capacity_does_not_authorize_create(self):
        for value, code in (("invalid", errno.EIO), ("100 0 0", errno.EOVERFLOW),
                            (f"{2**64 - 1} 4096 0", errno.EOVERFLOW)):
            (self.root / "quota").write_text(value)
            self.request(11, error=code)
        self.assertFalse(self.stage.exists())


if __name__ == "__main__":
    unittest.main()
