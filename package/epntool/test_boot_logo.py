import contextlib
import gzip
from http.server import BaseHTTPRequestHandler, HTTPServer
import io
import json
import os
from pathlib import Path
import random
import struct
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch
import zlib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import epntool


class BootLogoTest(unittest.TestCase):
    def setUp(self):
        self.tempdir = tempfile.TemporaryDirectory()
        self.addCleanup(self.tempdir.cleanup)
        self.output = Path(self.tempdir.name) / "logo.c8.gz"
        self.codec = epntool.logo_codec()
        self.original = (HERE.parents[1] / "board/rhodesisland/epass-next/logo"
                         / "boot-logo-480.rgb565.gz")

    def cli(self, *args):
        with contextlib.redirect_stdout(io.StringIO()) as result:
            epntool.main(["logo", *map(str, args)])
        return result.getvalue()

    def test_original_brand_rgb565_round_trip(self):
        self.cli("encode", "--rgb565", self.original, self.output)
        data = self.codec.read_asset(self.output)
        self.assertLess(len(data), 10 * 1024)
        self.assertEqual(data, self.codec.from_rgb565(self.original))
        raw = gzip.decompress(data)
        palette = struct.unpack_from("<256I", raw)
        indices = raw[self.codec.PALETTE_BYTES:]
        self.assertEqual(len(set(indices)), 64)
        words = [((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f)
                 for c in palette]
        rgb565 = gzip.decompress(self.original.read_bytes())
        self.assertTrue(all(words[index] == original for index, (original,) in
                            zip(indices, struct.iter_unpack("<H", rgb565))))

    def test_input_geometry_and_integrity(self):
        data = self.codec.from_rgb565(self.original)
        unpacked = gzip.decompress(data)
        for invalid in [data + b"\0", data + data, data[:-1], gzip.compress(unpacked + b"\0"),
                        gzip.compress(unpacked[:3] + b"\0" + unpacked[4:]),
                        bytes(self.codec.MAX_BYTES + 1)]:
            with self.subTest(size=len(invalid)):
                self.output.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    self.codec.read_asset(self.output)
        bad = bytearray(data)
        bad[-8] ^= 4
        self.output.write_bytes(bad)
        with self.assertRaisesRegex(ValueError, "gzip"):
            self.codec.read_asset(self.output)

    def test_compressed_limit_inclusive(self):
        data = self.codec.from_rgb565(self.original)
        extra = self.codec.MAX_BYTES - len(data) - 2
        padded = data[:3] + b"\x04" + data[4:10] + struct.pack("<H", extra) + bytes(extra) + data[10:]
        self.output.write_bytes(padded)
        self.assertEqual(len(self.codec.read_asset(self.output)), 65536)
        self.output.write_bytes(padded + b"\0")
        with self.assertRaisesRegex(ValueError, "65536"):
            self.codec.read_asset(self.output)

    def test_opaque_images_fit_to_panel(self):
        from PIL import Image
        img = Image.new("RGBA", (60, 60), (255, 0, 0, 255))
        img.paste((0, 255, 0, 0), (0, 0, 30, 60))
        png = self.output.with_suffix(".png")
        img.save(png)
        self.cli("encode", png, self.output)
        raw = gzip.decompress(self.codec.read_asset(self.output))
        palette = struct.unpack_from("<256I", raw)
        def pixel(x, y):
            return palette[raw[1024 + 480 * y + x]]
        self.assertEqual(pixel(250, 240), 0xffff0000)
        self.assertEqual(pixel(220, 240), 0xff000000)
        self.assertEqual(pixel(250, 0), 0xff000000)
        for size in ((481, 1), (1, 481), (720, 1280)):
            Image.new("RGB", size).save(png)
            raw = gzip.decompress(self.codec.from_image(png, 256))
            self.assertEqual(len(raw), 1024 + 480 * 480)

    def test_noise_fits_budget_and_single_color_fallback(self):
        from PIL import Image
        image = self.output.with_suffix(".png")
        Image.frombytes("RGB", (480, 480), random.Random(17).randbytes(480 * 480 * 3)).save(image)
        for budget in (65536, 12000, 300):
            with self.subTest(budget=budget):
                self.cli("encode", "--max-bytes", budget, image, self.output)
                data = self.codec.read_asset(self.output)
                self.assertLessEqual(len(data), budget)
                raw = gzip.decompress(data)
                self.assertEqual(len(raw), 1024 + 480 * 480)
                if budget == 300:
                    self.assertEqual(set(raw[1024:]), {0})
        with self.assertRaisesRegex(ValueError, "可容纳"):
            self.codec.from_image(image, 256, 1)

    def test_http_set_status_and_reset(self):
        from PIL import Image
        data = self.codec.from_rgb565(self.original)
        self.output.write_bytes(data)
        calls = []
        capacity = self.codec.MAX_BYTES
        class Handler(BaseHTTPRequestHandler):
            def reply(self, source, body=b""):
                calls.append((self.command, self.path, self.headers["Authorization"],
                              self.headers["Content-Type"], body))
                response = json.dumps(dict(source=source, capacity=capacity, gzip_len=len(body),
                                           gzip_crc32=zlib.crc32(body))).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(response)))
                self.end_headers()
                self.wfile.write(response)

            def do_PUT(self):
                self.reply("custom", self.rfile.read(int(self.headers["Content-Length"])))

            def do_GET(self):
                self.reply("default")

            def do_DELETE(self):
                self.reply("default")

            def log_message(self, *args):
                pass

        with HTTPServer(("127.0.0.1", 0), Handler) as server:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                url = f"http://127.0.0.1:{server.server_port}"
                with patch.dict(os.environ, {"BMC_TOKEN": "a" * 32}), \
                     patch("epntool_device.operation_lock", return_value=contextlib.nullcontext()):
                    self.cli("status", "--url", url)
                    self.cli("set", self.output, "--url", url)
                    self.cli("reset", "--url", url)
                    capacity = len(data) - 1
                    with self.assertRaisesRegex(ValueError, "可容纳"):
                        self.cli("set", self.output, "--url", url)
                    capacity = 300
                    png = self.output.with_suffix(".png")
                    Image.frombytes("RGB", (480, 480),
                                    random.Random(42).randbytes(480 * 480 * 3)).save(png)
                    self.cli("set", png, "--url", url)
            finally:
                server.shutdown()
                thread.join()
        self.assertEqual([c[0] for c in calls], ["GET", "GET", "PUT", "DELETE", "GET", "GET", "PUT"])
        self.assertTrue(all(c[1] == "/v1/boot-logo" and c[2] == "Bearer " + "a" * 32
                            for c in calls))
        self.assertEqual(calls[2][3:], ("application/octet-stream", data))
        self.assertLessEqual(len(calls[-1][-1]), capacity)
        self.assertEqual(len(gzip.decompress(calls[-1][-1])), 1024 + 480 * 480)


if __name__ == "__main__":
    unittest.main()
