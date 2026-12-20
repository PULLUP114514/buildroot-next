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


def fdt(nodes):
    names = bytearray()
    structure = bytearray()

    def emit(node, tree):
        structure.extend(struct.pack(">I", 1) + node + b"\0")
        structure.extend(bytes(-len(structure) % 4))
        for key, value in tree.items():
            if isinstance(value, dict):
                emit(key, value)
            else:
                structure.extend(struct.pack(">III", 3, len(value), len(names)) + value)
                structure.extend(bytes(-len(structure) % 4))
                names.extend(key + b"\0")
        structure.extend(struct.pack(">I", 2))

    emit(b"", nodes)
    structure.extend(struct.pack(">I", 9))
    start = 56 + len(structure)
    return struct.pack(">10I", 0xd00dfeed, start + len(names), 56, start, 40, 17, 16, 0,
                       len(names), len(structure)) + bytes(16) + structure + names


def boot_fit(platform=b"srgncity", kernel_address=0x40200000):
    import gzip
    import zlib

    def fit(node, data, attributes):
        attributes[b"data"] = data
        attributes[b"hash"] = {b"algo": b"crc32\0", b"value": struct.pack(">I", zlib.crc32(data))}
        return fdt({b"images": {node: attributes}})

    dtb = fdt({b"srgn,platform": platform + b"\0", b"chosen": {b"bootargs": b"ro\0"}})
    dtbs = fit(b"fdt-srgncity", dtb, {b"type": b"flat_dt\0", b"compression": b"none\0"})
    linux = bytearray(64)
    linux[56:60] = b"RSC\x05"
    struct.pack_into("<Q", linux, 16, len(linux))
    address = struct.pack(">I", kernel_address)
    kernel = fit(b"kernel", gzip.compress(linux, mtime=0),
                 {b"type": b"kernel\0", b"arch": b"riscv\0", b"os": b"linux\0",
                  b"compression": b"gzip\0", b"load": address, b"entry": address})
    return dtbs.ljust(1 << 20, b"\0") + kernel
