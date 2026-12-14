import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fel_uart import FelUART


class TestFelUART(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.port = root / "usb" / "1-2"
        self.port.mkdir(parents=True)
        for field, value in {"idVendor": "1f3a", "idProduct": "efe8", "busnum": "1", "devnum": "8"}.items():
            (self.port / field).write_text(value)
        self.image = root / "bridge.bin"
        self.image.write_bytes(os.urandom(64))
        self.sid = "12345678" * 4
        self.memory = {}
        self.ops = []
        self.called = []

    def run_xfel(self, argv, **kwargs):
        self.assertEqual(argv[0], "xfel")
        command, *args = argv[1:]
        data = b""
        self.called.append(command)
        if command == "sid":
            data = self.sid.encode()
        elif command == "version":
            data = b"ID=0x00185900(D1/F133)"
        elif command == "write":
            addr, filename = args
            self.memory[int(addr, 16)] = Path(filename).read_bytes()
        elif command == "read":
            addr, size, filename = args
            Path(filename).write_bytes(self.memory[int(addr, 16)][:int(size)])
        elif command == "exec":
            self.assertEqual(int(args[0], 16), FelUART.CODE)
            packet = self.memory[FelUART.MAILBOX]
            fields = list(FelUART.HEADER.unpack_from(packet))
            self.assertEqual(fields[0], FelUART.REQUEST)
            self.assertEqual(fields[5:9], [0x12345678] * 4)
            self.ops.append(fields[2])
            fields[0] = FelUART.REPLY
            inline = b""
            if fields[2] == 2:
                self.assertEqual(packet[0x100:], b"C3 query")
                self.memory[FelUART.RX] = b"C3 answer"
                fields[9] = len(self.memory[FelUART.RX])
                inline = self.memory[FelUART.RX]
            header = FelUART.HEADER.pack(*fields)
            self.memory[FelUART.MAILBOX] = (header.ljust(FelUART.INLINE_RX_OFFSET, b"\0") + inline).ljust(
                FelUART.INLINE_RX_OFFSET + FelUART.INLINE_RX_MAX, b"\0")
        else:
            self.fail(f"unexpected FEL command {command}")
        return subprocess.CompletedProcess(argv, 0, data, b"")

    def test_request_and_return(self):
        with mock.patch("fel_uart.subprocess.run", self.run_xfel):
            with FelUART(self.image, self.port, self.sid) as bridge:
                self.assertEqual(bridge.exchange(b"C3 query", .1), b"C3 answer")
                bridge.set_baud(1_500_000)
        self.assertEqual(self.ops, [1, 2, 6, 3])
        self.assertEqual(self.called[-2:], ["version", "sid"])

    def test_reject_new_usb_generation_before_transfer(self):
        bridge = FelUART(self.image, self.port, self.sid)
        (self.port / "devnum").write_text("9")
        with mock.patch("fel_uart.subprocess.run", self.run_xfel), self.assertRaises(RuntimeError):
            bridge.__enter__()
        self.assertFalse(self.called)

    def test_reject_wrong_sid_before_loading_bridge(self):
        with mock.patch("fel_uart.subprocess.run", self.run_xfel), self.assertRaises(ValueError):
            with FelUART(self.image, self.port, "0"*32):
                self.fail("wrong SID")
        self.assertEqual(self.called, ["version", "sid"])

    def test_reject_stale_receipt(self):
        with mock.patch("fel_uart.subprocess.run", self.run_xfel):
            with FelUART(self.image, self.port, self.sid) as bridge:
                stale = self.memory[FelUART.MAILBOX]
                with mock.patch.object(bridge, "_read", return_value=stale), self.assertRaises(OSError):
                    bridge.exchange(b"C3 query", .1)

    def test_timed_exchange_pairs_edges_with_this_command(self):
        with mock.patch("fel_uart.subprocess.run", self.run_xfel):
            with FelUART(self.image, self.port, self.sid) as bridge:
                request = b"\nCLOCK 0123456789abcdef\n"
                reply = b"\xa6\xa6EPCLOCK1 0123456789abcdef 100 1 1750100 1\n"
                def stamp(op, data, timeout, *, nonce):
                    self.assertEqual((op, data, timeout), (5, request, 2450))
                    self.memory[bridge.MARKS] = bridge.MARK_HEADER.pack(nonce, 2, 24, 42000024, 60, 42000060)
                    return reply
                with mock.patch.object(bridge, "_call", side_effect=stamp):
                    self.assertEqual(bridge.timed_exchange(request, 2.45),
                                     (reply, [(24, 60), (42000024, 42000060)]))

    def test_timed_exchange_rejects_stale_extra_missing_or_overlapping_marks(self):
        with mock.patch("fel_uart.subprocess.run", self.run_xfel):
            with FelUART(self.image, self.port, self.sid) as bridge:
                for request_id, count, raw, before1 in (
                        (123, 2, b"\xa6\xa6", 2000), (0, 3, b"\xa6\xa6\xa6", 2000),
                        (0, 2, b"\xa6", 2000), (0, 2, b"\xa6\xa6", 1001)):
                    with self.subTest(request_id=request_id, count=count, raw=raw, before1=before1):
                        self.memory[bridge.MARKS] = bridge.MARK_HEADER.pack(request_id, count, 1000, before1, 1002, 2002)
                        with mock.patch("fel_uart.secrets.randbits", return_value=0), \
                                mock.patch.object(bridge, "_call", return_value=raw), self.assertRaises(ValueError):
                            bridge.timed_exchange(b"CLOCK", 2.45)


if __name__ == "__main__":
    unittest.main()
