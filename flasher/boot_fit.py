"""Check the two inline FITs consumed by srgnboot's payload.c before erasing boot."""
import struct
import zlib

KERNEL_OFFSET = 1 << 20
KERNEL_ADDRESS = 0x40200000
KERNEL_LIMIT = 0x41000000 - KERNEL_ADDRESS


def require(valid):
    if not valid:
        raise ValueError("需要完整的 boot.itb，包含 srgncity 设备树和 1 MiB 处的 Linux 内核")


def tree(data, wanted, *, padded=False):
    require(len(data) >= 40)
    magic, total, pos, strings, reserve, version, compat, _, names_size, size = struct.unpack_from(">10I", data)
    end = pos + size
    require(magic == 0xd00dfeed and version >= 17 and 1 <= compat <= 17)
    require(total <= len(data) and (padded or total == len(data)))
    require(40 <= reserve <= pos <= end <= strings <= strings + names_size <= total)
    require(reserve % 8 == 0 and pos % 4 == 0)
    while True:
        require(reserve + 16 <= pos)
        if data[reserve:reserve + 16] == bytes(16):
            break
        reserve += 16

    def word():
        nonlocal pos
        require(pos + 4 <= end)
        value, = struct.unpack_from(">I", data, pos)
        pos += 4
        return value

    def name(at, limit):
        stop = data.find(b"\0", at, min(at + 256, limit))
        require(stop >= at and all(33 <= c <= 126 for c in data[at:stop]))
        return data[at:stop]

    stack, nodes = [], {}
    properties = False
    while True:
        token = word()
        if token == 1:  # FDT_BEGIN_NODE
            node = name(pos, end)
            require(len(stack) < 64 and bool(node) == bool(stack) and b"/" not in node)
            pos += (len(node) + 4) & ~3
            path = stack[-1] + b"/" + node.split(b"@")[0] if stack else b""
            if path in wanted:
                require(path not in nodes)
                nodes[path] = {}
            stack.append(path)
            properties = True
        elif token == 2:  # FDT_END_NODE
            require(stack)
            stack.pop()
            properties = False
        elif token == 3:  # FDT_PROP
            length, offset = word(), word()
            require(properties and pos + length <= end and offset < names_size)
            key = name(strings + offset, strings + names_size)
            require(key)
            if stack[-1] in nodes:
                props = nodes[stack[-1]]
                require(key not in props)
                props[key] = data[pos:pos + length]
            pos += (length + 3) & ~3
        elif token == 4:  # FDT_NOP
            require(stack)
        else:
            require(token == 9 and not stack and pos == end and nodes.keys() == wanted)
            return nodes


def image(data, path, attributes, *, kernel=False):
    hash_path = path + b"/hash"
    nodes = tree(data, {b"", b"/images", path, hash_path}, padded=not kernel)
    props, checksum = nodes[path], nodes[hash_path]
    require(all(props.get(k) == v + b"\0" for k, v in attributes.items()))
    if kernel:
        addresses = (struct.pack(">I", KERNEL_ADDRESS), struct.pack(">Q", KERNEL_ADDRESS))
        require(props.get(b"load") in addresses and props.get(b"entry") in addresses)
    payload = props.get(b"data")
    require(payload and checksum.get(b"algo") == b"crc32\0")
    require(checksum.get(b"value") == struct.pack(">I", zlib.crc32(payload)))
    return payload


def validate_boot(data):
    require(KERNEL_OFFSET + 40 <= len(data) <= 10 << 20)
    dtb = image(data[:KERNEL_OFFSET], b"/images/fdt-srgncity",
                {b"type": b"flat_dt", b"compression": b"none"})
    board = tree(dtb, {b"", b"/chosen"})
    require(board[b""].get(b"srgn,platform") == b"srgncity\0")
    args = board[b"/chosen"].get(b"bootargs", b"")
    require(len(args) >= 2 and args.endswith(b"\0"))
    payload = image(data[KERNEL_OFFSET:], b"/images/kernel",
                    {b"type": b"kernel", b"compression": b"gzip", b"arch": b"riscv", b"os": b"linux"},
                    kernel=True)
    decoder = zlib.decompressobj(16 + zlib.MAX_WBITS)
    try:
        kernel = decoder.decompress(payload, KERNEL_LIMIT + 1)
    except zlib.error as error:
        raise ValueError("boot.itb 的 Linux 内核 gzip 无效") from error
    require(decoder.eof and not decoder.unused_data and kernel[56:60] == b"RSC\x05")
    require(64 <= len(kernel) <= struct.unpack_from("<Q", kernel, 16)[0] <= KERNEL_LIMIT)
