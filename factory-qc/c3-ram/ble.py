"""Scan legacy BLE advertising channels with the board's C3 RAM firmware."""
import re
import secrets
import subprocess
import time


def scan_result(count, rssi, overflow, hci, meta, legacy, malformed):
    if not (0 <= count <= 256 and (-127 <= rssi <= 20 or rssi == 127)
            and overflow in (0, 1) and (not overflow or count == 256)
            and (count or rssi == 127)
            and 0 <= legacy <= meta <= hci <= 0xffffffff and 0 <= malformed <= hci
            and (not count or legacy)):
        raise ValueError("无效的 C3 BLE 扫描统计")
    detail = f"C3 RAM BLE 10s addresses={'≥' if overflow else ''}{count}"
    if rssi == 127:
        detail += " best_dBm=unavailable"
    else:
        detail += f" best_dBm={rssi}"
    if count:
        return 0, detail
    return 1, f"{detail} 未发现广播 HCI={hci} LE-meta={meta} legacy={legacy} malformed={malformed}"


def run(transport, image, trace=None):
    if __package__ or __name__ == "c3_ble":
        import c3_loader as loader
    else:
        import loader

    loader.load(transport, image)
    return probe(transport, trace=trace)


def run_combo(transport, image, *, scan=True, load_progress=None, scan_progress=None, clock_progress=None):
    """Reuse the same volatile C3 image for RF discovery and relative timing."""
    if __package__ or __name__ == "c3_ble":
        import c3_loader as loader
        import c3_timebase as timebase
    else:
        import loader
        import timebase
    if load_progress is not None:
        loader.load(transport, image, progress=load_progress)
    else:
        loader.load(transport, image)
    ble_result = (2, "操作员跳过 C3 BLE 扫描")
    if scan:
        try:
            ble_result = probe(transport, progress=scan_progress) if scan_progress is not None else probe(transport)
        except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
            ble_result = (1, f"C3 RAM BLE 扫描失败：{error}")
    if clock_progress is not None:
        return ble_result, timebase.run(transport, allow_reconnect=not scan, progress=clock_progress)
    return ble_result, timebase.run(transport, allow_reconnect=not scan)


def probe(transport, *, trace=None, progress=None):
    """Ping and run one new scan; can be repeated without another ROM load."""
    nonce = secrets.token_hex(8).encode()
    ping = b"\nPING " + nonce + b"\n"
    scan = b"\nSCAN " + nonce + b"\n"
    pattern = re.compile(rb"EPCSCAN1 " + nonce +
                         rb" (ERROR [\w-]+ -?\d+ [0-9a-f]{4}|BUSY|DONE (\d+) (-?\d+) ([01]) (\d+) (\d+) (\d+) (\d+))\r?\n")
    received = b""
    pong = acknowledged = False
    after_pong = b""
    reconnected = False
    scan_started = None
    if progress is not None:
        progress(0.0, 10.0)
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        request = scan if pong else ping
        try:
            chunk = transport.exchange(request, 0.6)
        except (OSError, RuntimeError, subprocess.SubprocessError) as err:
            try:
                changed = transport.generation != transport._generation()
            except FileNotFoundError:
                changed = True
            if not changed and getattr(err,"error_bits",0) == 2:
                chunk = err.received
                if trace: trace(b"[UART overrun]",chunk)
            elif not changed or reconnected or pong:
                raise
            else:
                transport.reconnect_after_execute()
                reconnected = True
                continue
        if trace: trace(request, chunk)
        received = (received + chunk)[-4096:]
        just_ponged = False
        if not pong and b"EPCPONG1 " + nonce + b" " in received:
            pong = True
            just_ponged = True
            after_pong = received.split(b"EPCPONG1 " + nonce + b" ", 1)[1]
            deadline = time.monotonic() + 26
        elif pong:
            after_pong = (after_pong + chunk)[-2048:]
        for reply in pattern.finditer(received):
            if reply[1].startswith(b"ERROR "):
                return 1, "C3 RAM PING 已确认：" + reply[1].decode()
            if reply[1] == b"BUSY":
                acknowledged = True
                if scan_started is None:
                    scan_started = time.monotonic()
            else:
                if progress is not None:
                    progress(10.0, 10.0)
                return scan_result(*map(int, reply.groups()[1:]))
        reset = re.search(rb"ESP-ROM:[^\n]*\r?\n.{0,100}?rst:(0x[0-9a-fA-F]+ \([^\r\n)]{1,60}\))",
                          after_pong, re.S)
        if reset:
            phase = "扫描已使能" if acknowledged else "扫描使能尚未确认"
            return 1, f"C3 RAM PING 已确认，{phase}时发生复位：{reset[1].decode('ascii', 'replace')}"
        if progress is not None and scan_started is not None:
            progress(min(time.monotonic() - scan_started, 9.9), 10.0)
        if just_ponged:
            continue
        time.sleep(0.4)
    if acknowledged:
        reason = "C3 RAM PING、扫描使能已确认，未收到最终计数"
    elif pong:
        reason = "C3 RAM PING 已确认，未确认扫描使能"
    else:
        reason = "未收到本轮 C3 RAM PONG"
    return 1, f"{reason}，UART 尾部={received[-192:]!r}"
