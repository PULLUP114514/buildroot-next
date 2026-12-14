"""R0.5 C3 QC RAM loader. The transport supplies the board-specific UART and reset."""
import functools
import hashlib
import operator
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import time


def checksum(data):
    return functools.reduce(operator.xor, data, 0xef)


def parse_image(blob):
    """Check the Espressif image, its C3 target, and physically aliased SRAM ranges."""
    if len(blob) < 32 or blob[0] != 0xe9 or not 1 <= blob[1] <= 16:
        raise ValueError("C3 RAM 镜像头无效")
    if struct.unpack_from("<H", blob, 12)[0] != 5 or blob[23] != 1:
        raise ValueError("需要含 SHA-256 的 ESP32-C3 RAM 镜像")
    entry, = struct.unpack_from("<I", blob, 4)
    segments = []
    physical = []
    index = 24
    combined = 0xef
    for _ in range(blob[1]):
        if index + 8 > len(blob):
            raise ValueError("C3 RAM 镜像段头缺失")
        addr, length = struct.unpack_from("<II", blob, index)
        index += 8
        if not length or length % 4 or index + length > len(blob):
            raise ValueError("C3 RAM 镜像段长度无效")
        # These boundaries are the IDF esp32c3 RAM-app linker ranges.
        # Upper SRAM is reserved for the ROM loader and its active stack.
        base = addr - 0x700000 if addr >= 0x40380000 else addr
        if (addr & 3 or not (0x3fc80000 <= base < base + length <= 0x3fcce710)
                or any(base < stop and start < base + length for start, stop in physical)):
            raise ValueError(f"C3 段不在独立的片内 SRAM 内：{addr:#x} + {length:#x}")
        physical.append((base, base + length))
        data = blob[index:index + length]
        combined = functools.reduce(operator.xor, data, combined)
        segments.append((addr, data))
        index += length
    end = index | 15
    if (len(blob) != end + 33 or any(blob[index:end]) or blob[end] != combined
            or hashlib.sha256(blob[:end + 1]).digest() != blob[end + 1:]):
        raise ValueError("C3 RAM 镜像校验失败")
    if entry & 1 or not any(a >= 0x40380000 and a <= entry < a + len(d) for a, d in segments):
        raise ValueError("C3 入口不在已加载的指令 SRAM 内")
    return entry, segments


def slip(payload):
    return b"\xc0" + payload.replace(b"\xdb", b"\xdb\xdd").replace(b"\xc0", b"\xdb\xdc") + b"\xc0"


def reset_banner(data):
    match = re.search(rb"rst:0x[0-9a-fA-F]+ \([^\r\n)]{1,60}\),boot:0x[0-9a-fA-F]+ \([^\r\n]{1,70}\)\r?\n", data)
    return match[0].decode().strip() if match else None


def rom(transport, opcode, payload=b"", check=0, result_size=0, wait=0.45, phase=""):
    request = struct.pack("<BBHI", 0, opcode, len(payload), check) + payload
    wire = transport.exchange(slip(request), wait)
    deadline = time.monotonic() + wait
    while True:
        if opcode in (0x05, 0x07, 0x06):
            reset = reset_banner(wire)
            if reset:
                raise ValueError(f"ESP32-C3 在 {phase} 期间复位：{reset}")
        for encoded in wire.split(b"\xc0")[1:-1]:
            frame = encoded.replace(b"\xdb\xdc", b"\xc0").replace(b"\xdb\xdd", b"\xdb")
            if len(frame) < 10 or frame[:2] != bytes((1, opcode)):
                continue
            size, = struct.unpack_from("<H", frame, 2)
            if size != len(frame) - 8:
                continue
            data = frame[8:]
            if len(data) < result_size + 2 or data[result_size]:
                raise ValueError(f"ESP ROM 拒绝命令 {opcode:#04x} {phase}（{data.hex()}）")
            return data[:result_size]
        if time.monotonic() >= deadline:
            if opcode in (0x05, 0x07, 0x06) and (b"ESP-ROM:" in wire or b"rst:0x" in wire):
                raise ValueError(f"ESP32-C3 在 {phase} 返回了启动输出：{wire[-256:]!r}")
            raise TimeoutError(f"ESP ROM 无应答：命令 {opcode:#04x} {phase}")
        wire += transport.exchange(b"", min(0.1, max(0.01, deadline - time.monotonic())))


FAST_BAUD = 750_000
BLOCK_SIZE = 0x1800


def load(transport, image, *, progress=None):
    blob = image if isinstance(image, bytes) else Path(image).read_bytes()
    entry, segments = parse_image(blob)
    total = sum(len(segment) for _, segment in segments)
    sent = 0
    if progress is not None:
        progress(0, total)
    for trial in range(4):
        try:
            rom(transport, 0x08, b"\x07\x07\x12\x20" + b"\x55" * 32)
            break
        except TimeoutError:
            if trial == 3:
                raise
    security = rom(transport, 0x14, result_size=20)
    flags, = struct.unpack_from("<I", security)
    chip_id, = struct.unpack_from("<I", security, 12)
    if chip_id != 5 or flags & 0x05:
        raise ValueError("目标不是支持普通 ROM RAM 下载的 ESP32-C3")
    fast_baud = False
    if hasattr(transport, "set_baud"):
        rom(transport, 0x0f, struct.pack("<II", FAST_BAUD, 0), phase=f"CHANGE_BAUDRATE baud={FAST_BAUD}")
        transport.set_baud(FAST_BAUD)
        fast_baud = True
        time.sleep(0.02)
    block_size = BLOCK_SIZE
    try:
        for address, segment in segments:
            blocks = (len(segment) + block_size - 1) // block_size
            rom(transport, 0x05, struct.pack("<4I", len(segment), blocks, block_size, address),
                phase=f"MEM_BEGIN addr={address:#010x} size={len(segment)}")
            for seq in range(blocks):
                chunk = segment[seq * block_size:(seq + 1) * block_size]
                rom(transport, 0x07, struct.pack("<4I", len(chunk), seq, 0, 0) + chunk,
                    checksum(chunk), wait=0.8, phase=f"MEM_DATA addr={address:#010x} block={seq+1}/{blocks}")
                sent += len(chunk)
                if progress is not None:
                    progress(sent, total)
        try:
            rom(transport, 0x06, struct.pack("<II", 0, entry), phase=f"MEM_END entry={entry:#010x}")
        except TimeoutError:
            pass  # UART handoff can truncate MEM_END's acknowledgement.
        except (OSError, RuntimeError, subprocess.SubprocessError) as err:
            if getattr(err, "error_bits", 0) == 2:
                # The bridge returned its receipt, but may have lost MEM_END's UART ACK.
                reset = reset_banner(err.received)
                if reset:
                    raise ValueError(f"ESP32-C3 在 MEM_END 后复位：{reset}") from err
                return
            transport.reconnect_after_execute()
            fast_baud = False  # reconnect_after_execute() re-opens UART3 at 115200.
    finally:
        if fast_baud:
            try:
                transport.set_baud(115200)
            except (OSError, RuntimeError, subprocess.SubprocessError):
                if sys.exc_info()[0] is None:
                    transport.reconnect_after_execute()


def run(transport, image, *, progress=None):
    if progress is not None:
        load(transport, image, progress=progress)
    else:
        load(transport, image)
    nonce = secrets.token_hex(8).encode()
    response = re.compile(rb"EPCQ1 " + nonce + rb" spi=([01]) part=(-?\d+) status=(-?\d+) raw=(-?\d+) mv=(-?\d+)\r?\n")
    received = b""
    for probe in range(12):
        try:
            chunk = transport.exchange(b"\nPROBE " + nonce + b"\n", 0.6)
        except (OSError, RuntimeError, subprocess.SubprocessError):
            if probe: raise
            transport.reconnect_after_execute()
            continue
        received = (received + chunk)[-4096:]
        match = response.search(received)
        if match:
            break
        time.sleep(0.15)
    else:
        raise TimeoutError("C3 SRAM 固件未返回本轮 UART 挑战")
    spi, part, status, raw, mv = map(int, match.groups())
    part_ok = 0 <= part <= 255 and part & 0x78 == 0x10 and 0 <= status <= 255
    charge = ("idle", "precharge", "fast", "done")[(status >> 3) & 3] if part_ok else "unknown"
    return {
        "bmc_uart": (0, f"C3 SRAM UART nonce={nonce.decode()} SPI slave init={spi}"),
        "charger": (0 if part_ok else 1, f"BQ25601 part={part} REG08={status} charge={charge}"),
        "battery": (0 if 2500 <= mv <= 4450 and 0 <= raw <= 4095 else 1,
                    f"{mv * 1000} µV, ADC={raw}, charge={charge}" if mv >= 0 else f"无校准电压，ADC={raw}"),
    }
