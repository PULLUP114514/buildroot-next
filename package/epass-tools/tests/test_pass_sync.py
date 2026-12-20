"""Exercise both inbox clients. To include the UI, cache its Buildroot source tarball in dl/."""
import base64
import binascii
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest
import zlib


ROOT = Path(__file__).resolve().parents[3]
BOARD = ROOT / "board/rhodesisland/epass-next/src"
DRM = ROOT / "package/epass_drm_app"


def record(seq, body=None):
    if body is None:
        body = zlib.compress(b"\x00\x01\x00A\x00\x00", wbits=-15)
    frame = b"\x02\x02" + seq.to_bytes(8, "big") + body
    frame += binascii.crc_hqx(frame, 0xffff).to_bytes(2, "little")
    return dict(seq=seq, ts=0, count=seq, span_m=1, rssi=-45, awake=0,
                b64=base64.b64encode(frame).decode())


@unittest.skipUnless(shutil.which("cc"), "requires cc and zlib")
class PassSync(unittest.TestCase):
    client = "cli"

    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.binary = Path(tmp.name) / "test"
        command = ["cc", "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror",
                   "-I", BOARD, Path(__file__).with_name("pass_sync.c")]
        if cls.client == "ui":
            version = re.search(r"EPASS_DRM_APP_VERSION = (\w+)",
                                (DRM / "epass_drm_app.mk").read_text())[1]
            archive = ROOT / "dl/epass_drm_app" / f"epass_drm_app-{version}.tar.gz"
            if not archive.exists():
                raise unittest.SkipTest("cache the epass_drm_app source tarball to test the UI")
            with tarfile.open(archive) as tar:
                tar.extractall(tmp.name, filter="data")
            source, = Path(tmp.name).iterdir()
            subprocess.run([ROOT / "support/scripts/apply-patches.sh", "-s", source, DRM, "*.patch"],
                           check=True)
            command.extend(["-DTEST_UI", "-DEPASS_PC_TARGET", "-DSTREETPASS_TEST",
                            '-DSP_STORE_DIR="store"', "-I", source / "src", "-ffunction-sections",
                            "-Wl,--gc-sections", source / "src/system/streetpass.c",
                            source / "src/utils/cJSON.c"])
        for name in ("fopen", "mkdir", "time", "inflateInit2_", "inflate", "fsync"):
            command.append("-Wl,--wrap=" + name)
        subprocess.run([*command, "-lz", "-lm", "-o", cls.binary], check=True)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.store = self.root / "store"
        self.items = [record(i) for i in (11, 12, 13)]

    def sync(self, *pages, fault="", error=False, now=100):
        (self.root / "ble_request").touch()
        stdin = "".join(json.dumps(dict(unread=len(p), items=p), separators=(",", ":")) + "\n"
                        for p in pages)
        result = subprocess.run([self.binary, self.client, fault], cwd=self.root, input=stdin,
                                text=True, capture_output=True, timeout=5, env=dict(os.environ, NOW=str(now)))
        self.assertEqual(result.returncode, int(error), (result.stdout, result.stderr))
        self.assertFalse((self.store / "inbox.jsonl.tmp").exists())
        return [int(n) for n in re.findall(r"^pop (\d+)$", result.stdout, re.MULTILINE)]

    def rows(self, name="inbox"):
        path = self.store / (name + ".jsonl")
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def check_inbox(self, seqs):
        self.assertEqual(sorted((r["last_seq"], r["count"], r["unread"]) for r in self.rows()),
                         [(s, s, s) for s in seqs])

    def test_transient_failure_and_retry(self):
        for fault in ("init", "inflate", "file"):
            with self.subTest(fault=fault):
                self.assertEqual(self.sync(self.items, fault=fault, error=True), [0])
                self.check_inbox([])
                self.assertFalse(self.rows("rejected"))
        self.assertEqual(self.sync(self.items, []), [0, 13])
        self.check_inbox([11, 12, 13])

    def test_prior_page_committed_before_failure(self):
        self.assertEqual(self.sync(self.items[:1], self.items[1:], fault="init",
                                   error=self.client == "cli"), [0, 11])
        self.check_inbox([11])
        self.assertEqual(self.sync(self.items[1:], []), [0, 13])
        self.check_inbox([11, 12, 13])

    def test_zero_timestamp_retry_after_rename(self):
        self.assertEqual(self.sync(self.items, fault="dir", error=True), [0])
        self.check_inbox([11, 12, 13])
        self.assertEqual(self.sync(self.items, [], now=200), [0, 13])
        self.check_inbox([11, 12, 13])

    def test_invalid_envelope_stops_before_next_item(self):
        for bad in ({"seq": 12, "ts": 0}, dict(record(12), b64="AA=="),
                    dict(record(12), seq=0), dict(record(12), b64="AA" + record(12)["b64"][2:])):
            self.items[1] = bad
            self.assertEqual(self.sync(self.items, error=True), [0])
            self.check_inbox([])
            self.assertFalse(self.rows("rejected"))

    def test_permanent_corruption_needs_durable_quarantine(self):
        self.items[1] = record(12, b"\xff\xff")
        self.assertEqual(self.sync(self.items, fault="file", error=True), [0])
        self.check_inbox([])
        self.assertFalse(self.rows("rejected"))
        for _ in range(2):
            self.assertEqual(self.sync(self.items, []), [0, 13])
            self.check_inbox([11, 13])
            rejected, = self.rows("rejected")
            self.assertEqual((rejected["seq"], rejected["reason"]), (12, "invalid-body"))
            self.assertEqual(bytes.fromhex(rejected["frame"]), base64.b64decode(self.items[1]["b64"]))


class UiPassSync(PassSync):
    client = "ui"


if __name__ == "__main__":
    unittest.main()
