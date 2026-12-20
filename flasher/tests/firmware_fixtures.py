"""Minimal host fixtures with the project and image roles used on the device."""
import struct


def esp_firmware(bootloader=False, project=b"epass_bmc"):
    header = bytearray(24)
    header[0:2] = b"\xe9\x01"
    struct.pack_into("<H", header, 12, 5)
    data = bytearray(256)
    if bootloader:
        address = 0x3fcd5830
        data[0] = 0x50
    else:
        address = 0x3c000020
        struct.pack_into("<I", data, 0, 0xabcd5432)
        struct.pack_into("32s", data, 48, project)
    checksum = 0xef
    for byte in data:
        checksum ^= byte
    return bytes(header + struct.pack("<II", address, len(data)) + data + bytes(15) + bytes([checksum]))
