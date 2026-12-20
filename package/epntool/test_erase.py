import asyncio
from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import AsyncMock, Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import epntool as tool
import epntool_erase as erase


class EraseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.images = self.root / "images"
        (self.images / "uopbridge").mkdir(parents=True)
        (self.images / "uopbridge/bridge-srgncity.bin").write_bytes(bytes(12) + b"EPBRG001" + bytes(8))
        self.worker = self.images / "erase-nand.bin"
        self.worker.write_bytes(bytes(4) + b"EPNER002" + bytes(128))
        self.usb = tool.backend("flash")
        self.usb.USB_DEVICES = self.root / "usb"
        self.port = self.usb.USB_DEVICES / "1-1"
        self.port.mkdir(parents=True)
        (self.port / "devnum").write_text("1")
        (self.port / "idVendor").write_text("1f3a")
        (self.port / "idProduct").write_text("efe8")
        self.args = tool.parser().parse_args(["erase"])
        for mock in (patch.object(tool, "backend", return_value=self.usb),
                     patch.object(tool, "need_tools"), patch.object(tool, "buildroot", return_value=self.images),
                     patch.object(erase.importlib.util, "find_spec", return_value=True)):
            mock.start()
            self.addCleanup(mock.stop)

    def test_preview_does_not_connect_or_require_release(self):
        self.args.dry_run = True
        with patch.object(self.usb, "usb_id", side_effect=AssertionError), redirect_stdout(io.StringIO()) as out:
            asyncio.run(tool.dispatch(self.args))
        self.assertIn("不重装", out.getvalue())

    def test_ambiguous_and_wrong_port_stop_before_fel(self):
        with patch.object(tool, "wait_flash_usb", AsyncMock()) as wait:
            self.args.usb_port = self.root / "other"
            with self.assertRaisesRegex(RuntimeError, "仅连接"):
                asyncio.run(erase.erase(self.args))
            self.args.usb_port = None
            second = self.usb.USB_DEVICES / "1-2"
            second.mkdir()
            (second / "idVendor").write_text("1d6b")
            (second / "idProduct").write_text("0203")
            with self.assertRaisesRegex(RuntimeError, "仅连接"):
                asyncio.run(erase.erase(self.args))
            wait.assert_not_awaited()

    def test_old_worker_rejected_before_fel(self):
        self.worker.write_bytes(bytes(4) + b"EPNER001" + bytes(128))
        with patch.object(self.usb, "usb_id", side_effect=AssertionError):
            with self.assertRaisesRegex(ValueError, "erase-nand.bin"):
                asyncio.run(erase.erase(self.args))

    def simulate_nand(self, blocks, fault=None):
        memory = {}
        self.commands = []

        def transfer(cmd, **kwargs):
            _, op, address, *params = cmd
            if op == "write":
                memory[address] = Path(params[0]).read_bytes()
            elif op == "exec":
                self.assertEqual(address, "0x20060")
                command, start, skipped, expected, rc, *sid = erase.HEADER.unpack(memory["0x20000"])
                self.commands.append(command)
                self.assertEqual(rc, -1)
                self.assertEqual(sid, [0x11111111] * 4)
                if command == 1:
                    self.assertEqual((start, skipped, expected), (0, 0, 0))
                    end, bad = 0, 0
                else:
                    self.assertEqual(command, 2)
                    self.assertEqual(expected, blocks)
                    self.assertEqual(start, (len(self.commands) - 2) * 8)
                    self.assertEqual(skipped, int(start > 0))
                    end, bad = start + 8, 1 + int(start + 8 == blocks)
                reply = [0x454e4f44, end, bad, blocks, 0, *sid]
                if fault and command == fault[0]:
                    reply[fault[1]] = fault[2]
                memory["0x20000"] = erase.HEADER.pack(*reply)
            else:
                self.assertEqual(op, "read")
                Path(params[1]).write_bytes(memory[address])

        with patch.object(erase.subprocess, "run", side_effect=transfer), redirect_stdout(io.StringIO()) as out:
            erase.erase_nand(self.usb, self.port, self.worker, "1" * 32)
        return out.getvalue()

    def test_fel_batches_match_probed_capacity(self):
        for blocks in (1024, 2048, 4096):
            with self.subTest(blocks=blocks):
                output = self.simulate_nand(blocks)
                self.assertEqual(self.commands, [1] + [2] * (blocks // 8))
                self.assertIn(f"{blocks // 8} MiB", output)
                self.assertIn(f"{blocks}/{blocks}，保留坏块 2", output)

    def test_invalid_probe_never_erases(self):
        for field, value in ((0, 0), (1, 8), (2, 1), (3, 0), (3, 1025), (3, 8192),
                             (4, -2), (5, 0)):
            with self.subTest(field=field, value=value), self.assertRaises(RuntimeError):
                self.simulate_nand(2048, (1, field, value))
            self.assertEqual(self.commands, [1])

    def test_bad_receipt_stops_next_batch(self):
        for field, value in ((0, 0), (1, 7), (2, 9), (3, 1024), (4, -7), (8, 0)):
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                self.simulate_nand(2048, (2, field, value))
            self.assertEqual(self.commands, [1, 2])

    def test_sid_mismatch_before_bridge_and_after_reboot(self):
        with patch.object(tool, "wait_flash_usb", AsyncMock()), patch.object(tool, "wait_flash_cdc", AsyncMock()), \
                patch.object(tool, "inject_bridge", AsyncMock()) as inject, patch.object(erase, "erase_nand"), \
                patch.object(erase, "erase_peripherals") as peripherals, patch.object(erase, "fel_sid") as identify:
            identify.side_effect = ["a", "b"]
            with self.assertRaisesRegex(RuntimeError, "加载桥前"):
                asyncio.run(erase.erase(self.args))
            inject.assert_not_awaited()
            peripherals.assert_not_called()
            identify.side_effect = ["a", "a", "b"]
            with self.assertRaisesRegex(RuntimeError, "擦除后"):
                asyncio.run(erase.erase(self.args))
            peripherals.assert_called_once()

    def test_ch32_only_reads_back_after_erase(self):
        (self.port / "idVendor").write_text("1a86")
        (self.port / "idProduct").write_text("8010")
        (self.port / "serial").write_text(self.usb.BRIDGE_SERIAL)
        self.args.openocd = Path("openocd")
        def dump(*cmd, cwd, timeout):
            self.assertNotIn("program", " ".join(cmd))
            (cwd / "readback.bin").write_bytes(contents)
        with patch.object(self.usb, "run", side_effect=dump), patch.object(self.usb, "erase_touch") as wipe:
            contents = b"\xff" * self.usb.CH32_FLASH_SIZE
            self.usb.flash_touch(self.args, self.port, erase_only=True)
            wipe.assert_called_once_with(self.port)
            contents = contents[:-1] + b"\x00"
            with self.assertRaisesRegex(ValueError, "回读不一致"):
                self.usb.flash_touch(self.args, self.port, erase_only=True)

    def test_ch32_probes_before_mass_erase(self):
        try:
            import usb.core
        except ImportError:
            self.skipTest("需要 host-epntool 的 PyUSB")
        (self.port / "busnum").write_text("1")
        bridge = Mock(serial_number=self.usb.BRIDGE_SERIAL)
        bridge.write.return_value = 4
        with patch.object(usb.core, "find", return_value=bridge), patch.object(usb.util, "dispose_resources"):
            bridge.read.return_value = bytes.fromhex("82 0d 05 4e 00 00 00 00")
            with self.assertRaisesRegex(RuntimeError, "CH32V006"):
                self.usb.erase_touch(self.port)
            bridge.write.assert_called_once()
            bridge.write.reset_mock()
            bridge.read.side_effect = [bytes.fromhex(s) for s in (
                "82 0d 05 4e 00 62 06 20", "82 02 01 01", "82 0d 01 ff")]
            self.usb.erase_touch(self.port)
            self.assertEqual([c.args[1].hex() for c in bridge.write.call_args_list],
                             ["810d0102", "81020101", "810d01ff"])

    def test_esp_reboot_requires_blank_digest(self):
        try:
            import esptool
            from esptool.targets import esp32c3
        except ImportError:
            self.skipTest("需要 host-epntool 的 esptool")
        esp = Mock(secure_download_mode=False)
        esp.run_stub.return_value = esp
        esp.get_flash_encryption_enabled.return_value = False
        esp.get_secure_boot_enabled.return_value = False
        self.usb.bridge_device = lambda: self.port
        self.usb.bridge_serial_device = lambda path: self.port.resolve()
        self.usb.bridge_control = Mock()
        self.usb.request_rescue_fel = Mock()
        self.usb.flash_touch = Mock()
        with patch.object(esp32c3, "ESP32C3ROM", return_value=esp), patch.object(esptool, "attach_flash"), \
                patch.object(esptool.cmds, "detect_flash_size", return_value="4MB"), \
                patch.object(esptool, "erase_flash") as wipe, patch.object(erase.time, "sleep"):
            esp.flash_md5sum.return_value = "stale"
            with self.assertRaisesRegex(RuntimeError, "空白校验"):
                erase.erase_peripherals(self.usb, self.port, "cdc", self.args)
            self.usb.request_rescue_fel.assert_not_called()
            wipe.assert_called_once_with(esp)
            esp.flash_md5sum.return_value = erase.hashlib.md5(b"\xff" * (4 << 20)).hexdigest()
            erase.erase_peripherals(self.usb, self.port, "cdc", self.args)
            self.usb.request_rescue_fel.assert_called_once_with(self.port)
