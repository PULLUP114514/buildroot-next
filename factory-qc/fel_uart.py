"""R0.5 D1s BROM FEL → SRAM UART3 → ESP32-C3 ROM, without re-enumeration."""
import math
import secrets
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


class UARTTransferError(OSError):
    """The SRAM helper returned, but UART line status invalidated the response."""
    def __init__(self, error_bits, received):
        self.error_bits = error_bits
        self.received = received
        super().__init__(f"UART3 错误位 {error_bits:#x}，收到 {len(received)} 字节")


class FelUART:
    CODE = 0x30000
    MAILBOX = 0x31000
    INLINE_RX_OFFSET = 0x40
    INLINE_RX_MAX = 192
    MARKS = 0x35040
    RX = 0x35100
    MAX_TX = 14336
    MAX_RX = 4096
    REQUEST = 0x51554152
    REPLY = 0x51554153
    HEADER = struct.Struct("<11I")
    MARK_HEADER = struct.Struct("<II4Q")

    def __init__(self, image, port, sid, *, reset_c3=True):
        self.image = Path(image)
        self.port = Path(port)
        self.sid = sid.lower()
        self.reset_c3 = reset_c3
        if len(self.sid) != 32 or any(c not in "0123456789abcdef" for c in self.sid):
            raise ValueError("无效 D1s SID")
        self.words = [int(self.sid[i:i+8], 16) for i in range(0, 32, 8)]
        self.generation = self._generation()
        self.tmp = None
        self.attached = False

    def _generation(self):
        return tuple((self.port / field).read_text().strip() for field in ("busnum", "devnum"))

    def _fel(self, *args):
        matches = []
        for device in self.port.parent.iterdir():
            try:
                if ((device / "idVendor").read_text().strip(), (device / "idProduct").read_text().strip()) == ("1f3a", "efe8"):
                    matches.append(device)
            except FileNotFoundError:
                continue
        if matches != [self.port] or self._generation() != self.generation:
            raise RuntimeError("D1s FEL 端口或 USB 实例已改变，停止临时 BMC 检查")
        return subprocess.run(["xfel", *map(str, args)], check=True, capture_output=True, timeout=12).stdout

    def _check_identity(self):
        if "0x00185900" not in self._fel("version").decode():
            raise ValueError("需要 D1/F133 原生 FEL")
        if self._fel("sid").decode().strip().lower() != self.sid:
            raise ValueError("D1s SID 与目标板不一致")

    def _read(self, address, length):
        path = Path(self.tmp.name) / "reply"
        path.unlink(missing_ok=True)
        self._fel("read", hex(address), length, path)
        data = path.read_bytes()
        if len(data) != length:
            raise OSError("FEL 读取长度不符")
        return data

    def _call(self, op, data=b"", wait_ms=0, *, nonce=None):
        if nonce is None:
            nonce = secrets.randbits(32)
        header = self.HEADER.pack(self.REQUEST, nonce, op, len(data), wait_ms, *self.words, 0, 0)
        path = Path(self.tmp.name) / "request"
        path.write_bytes(header.ljust(0x100, b"\0") + data)
        self._fel("write", hex(self.MAILBOX), path)
        self._fel("exec", hex(self.CODE))
        block = self._read(self.MAILBOX, self.INLINE_RX_OFFSET + self.INLINE_RX_MAX)
        reply = self.HEADER.unpack_from(block, 0)
        if reply[:9] != (self.REPLY, nonce, op, len(data), wait_ms, *self.words):
            raise OSError("SRAM 串口桥未返回本次请求的回执")
        size, error = reply[-2:]
        if size > self.MAX_RX:
            raise OSError(f"SRAM UART3 收发失败，错误位 {error:#x}，接收长度 {size}")
        if not size:
            data = b""
        elif size <= self.INLINE_RX_MAX and len(block) >= self.INLINE_RX_OFFSET + size:
            data = block[self.INLINE_RX_OFFSET:self.INLINE_RX_OFFSET + size]
        else:
            data = self._read(self.RX, size)
        if error:
            raise UARTTransferError(error, data)
        return data

    def __enter__(self):
        if self.tmp is not None:
            raise RuntimeError("FEL 串口桥已打开")
        self._check_identity()
        binary = self.image.read_bytes()
        if not 0 < len(binary) <= 4096:
            raise ValueError("SRAM 串口桥大小越界")
        self.tmp = tempfile.TemporaryDirectory(prefix="epass-qc-uart-")
        try:
            self._fel("write", hex(self.CODE), self.image)
            if self._read(self.CODE, len(binary)) != binary:
                raise OSError("SRAM 串口桥代码回读不一致")
            self._call(1 if self.reset_c3 else 4)
            self.attached = True
        except BaseException:
            self.tmp.cleanup()
            self.tmp = None
            raise
        return self

    def set_baud(self, baud):
        """Switch D1s UART3 baud rate while the bridge is open."""
        if self.tmp is None:
            raise RuntimeError("FEL 串口桥未打开")
        if not 9600 <= baud <= 1_500_000:
            raise ValueError("不支持的 UART 波特率")
        self._call(6, wait_ms=baud)

    def exchange(self, data, timeout_s):
        """Return available raw UART bytes, including replies received during transmission."""
        self._validate_transfer(data, timeout_s)
        return self._call(2, data, math.ceil(timeout_s * 1000))

    def _validate_transfer(self, data, timeout_s):
        if self.tmp is None:
            raise RuntimeError("FEL 串口桥未打开")
        if len(data) > self.MAX_TX or not 0 < timeout_s <= 2.5:
            raise ValueError("串口桥单次发送最多 14336 字节，响应窗口须在 (0, 2.5] 秒内")

    def timed_exchange(self, data, timeout_s):
        """Return raw bytes and two (before, after) D1s rdtime marker brackets."""
        self._validate_transfer(data, timeout_s)
        nonce = secrets.randbits(32)
        rx = self._call(5, data, math.ceil(timeout_s * 1000), nonce=nonce)
        log = self._read(self.MARKS, self.MARK_HEADER.size)
        echoed, count, before0, before1, after0, after1 = self.MARK_HEADER.unpack(log)
        if echoed != nonce or count != 2 or rx.count(b"\xa6") != 2:
            raise ValueError(f"时基采样未取得本轮两次 UART 标记：计数={count}，收到字节={rx[:180]!r}")
        if not before0 <= after0 < before1 <= after1:
            raise ValueError("D1s 时基标记区间顺序无效")
        return rx, [(before0, after0), (before1, after1)]

    def reconnect_after_execute(self):
        """A C3 pin transition at MEM_END can reset D1s while C3 SRAM stays live."""
        deadline = time.monotonic() + 8
        self.attached = False
        while time.monotonic() < deadline:
            try:
                generation = self._generation()
                if generation != self.generation and (self.port / "idProduct").read_text().strip() == "efe8":
                    self.generation = generation
                    self._check_identity()
                    self._fel("write", hex(self.CODE), self.image)
                    if self._read(self.CODE, self.image.stat().st_size) != self.image.read_bytes():
                        raise OSError("FEL 重枚举后串口桥回读失败")
                    self._call(4)
                    self.attached = True
                    return
            except FileNotFoundError:
                pass
            time.sleep(.1)
        raise TimeoutError("C3 RAM 交接后未找到原端口上重新枚举的同 SID D1s")

    def __exit__(self, kind, error, traceback):
        try:
            if self.attached:
                self._call(3)
                self._check_identity()
        except Exception as cleanup_error:
            if error is None:
                raise
            print(f"恢复 D1s UART 时钟/复核 FEL 失败：{cleanup_error}", file=sys.stderr)
        finally:
            self.tmp.cleanup()
            self.tmp = None
