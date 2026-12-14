import hashlib
import struct
import unittest
from unittest.mock import patch

import loader


def image():
    header = bytearray(24)
    header[:2] = b"\xe9\x01"
    entry = 0x40380000
    struct.pack_into("<I", header, 4, entry)
    header[12], header[23] = 5, 1
    data = b"\x00\xc0\xdb\xff" * 1600
    raw = header + struct.pack("<II", entry, len(data)) + data
    raw.extend(b"\0" * (15 - len(raw) % 16))
    raw.append(loader.checksum(data))
    return bytes(raw) + hashlib.sha256(raw).digest()


class Transport:
    def __init__(self):
        self.loaded = bytearray()
        self.commands = []

    def exchange(self, data, timeout_s):
        if data.startswith(b"\nPROBE "):
            token = data.split()[1]
            return b"EPCQ1 " + token + b" spi=1 part=16 status=20 raw=2700 mv=3741\n"
        packet = data[1:-1].replace(b"\xdb\xdc", b"\xc0").replace(b"\xdb\xdd", b"\xdb")
        direction, opcode, size, check = struct.unpack_from("<BBHI", packet)
        assert direction == 0 and size == len(packet) - 8
        self.commands.append(opcode)
        response = b""
        if opcode == 0x14:
            response = struct.pack("<3I2I", 0, 0, 0, 5, 1)
        elif opcode == 0x07:
            chunk = packet[24:]
            assert check == loader.checksum(chunk)
            self.loaded.extend(chunk)
        response += bytes(4)
        return loader.slip(struct.pack("<BBHI", 1, opcode, len(response), 0) + response)


class LoaderTest(unittest.TestCase):
    def test_split_rom_reset_aborts_mem_data_before_next_block(self):
        class ResetTransport(Transport):
            def exchange(self, data, timeout_s):
                if not data:
                    return b"TCH_RTC_RST),boot:0x7 (DOWNLOAD(USB/UART0/1))\r\nwaiting for download\r\n"
                if data[:3]==b"\xc0\0\x07":
                    self.commands.append(7)
                    return b"ESP-ROM:esp32c3-api1-20210207\r\nrst:0x13 (GLI"
                return super().exchange(data,timeout_s)
        transport=ResetTransport()
        with self.assertRaisesRegex(ValueError,r"MEM_DATA addr=0x40380000 block=1/2.*GLITCH_RTC_RST"):
            loader.load(transport,image())
        self.assertEqual(transport.commands,[8,0x14,5,7])

    def test_mem_end_overrun_hands_off_to_application_probe(self):
        class EndOverrun(Transport):
            def exchange(self,data,timeout_s):
                if data[:3]==b"\xc0\0\x06":
                    err=OSError("FIFO overrun")
                    err.error_bits=2
                    err.received=b"EPCBOOT app_main\n"
                    raise err
                return super().exchange(data,timeout_s)
        bus=EndOverrun()
        results=loader.run(bus,image())
        self.assertEqual(results["bmc_uart"][0],0)

    def test_ram_only_transfer(self):
        bus = Transport()
        measured = loader.run(bus, image())
        self.assertEqual(bus.commands, [8, 20, 5, 7, 7, 6])
        self.assertEqual(bus.loaded, loader.parse_image(image())[1][0][1])
        self.assertEqual({k: value[0] for k, value in measured.items()},
                         {"bmc_uart": 0, "charger": 0, "battery": 0})

    def test_invalid_image_stops_before_uart(self):
        for address in (0x42000000, 0x50000000, 0x60000000, 0x3fcd0000):
            invalid = bytearray(image())
            struct.pack_into("<I", invalid, 24, address)
            bus = Transport()
            with self.assertRaises(ValueError):
                loader.run(bus, bytes(invalid))
            self.assertEqual(bus.commands, [])
        invalid = bytearray(image())
        invalid[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "校验"):
            loader.parse_image(bytes(invalid))

    def test_wrong_chip_stops_before_mem_begin(self):
        wrong = struct.pack("<3I2I", 0, 0, 0, 9, 1)
        with patch.object(loader, "rom", side_effect=[b"", wrong]) as rom:
            with self.assertRaisesRegex(ValueError, "目标"):
                loader.run(Transport(), image())
        self.assertEqual(rom.call_count, 2)

    def test_progress_reports_monotonic_bytes_through_total(self):
        blob = image()
        total = sum(len(seg) for _, seg in loader.parse_image(blob)[1])
        events = []
        bus = Transport()
        loader.run(bus, blob, progress=lambda cur, tot: events.append((cur, tot)))
        self.assertEqual(events[0], (0, total))
        self.assertEqual(events[-1], (total, total))
        self.assertEqual([cur for cur, _ in events], sorted(cur for cur, _ in events))
        self.assertTrue(all(tot == total for _, tot in events))

    def test_load_switches_to_fast_baud_and_restores_115200(self):
        class BaudTransport(Transport):
            def __init__(self):
                super().__init__()
                self.bauds = []

            def set_baud(self, baud):
                self.bauds.append(baud)

        bus = BaudTransport()
        with patch("loader.time.sleep"):
            loader.load(bus, image())
        self.assertEqual(bus.commands, [8, 0x14, 0x0f, 5, 7, 7, 6])
        self.assertEqual(bus.bauds, [loader.FAST_BAUD, 115200])
        self.assertEqual(bus.loaded, loader.parse_image(image())[1][0][1])


if __name__ == "__main__":
    unittest.main()
