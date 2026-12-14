"""Measure C3 SYSTIMER microseconds relative to D1s rdtime using UART markers."""
import math
import re
import secrets
from statistics import median
import subprocess
import time

D1_HZ = 24_000_000
UART_BAUD = 115200
SAMPLES = 4
UINT32_MAX = (1 << 32) - 1
ERRORS = (OSError, RuntimeError, ValueError, subprocess.SubprocessError)


def calculate(c3_before, c3_width, d1_brackets):
    if (len(c3_before) != 2 or len(c3_width) != 2 or len(d1_brackets) != 2 or
            any(len(pair) != 2 for pair in d1_brackets)):
        raise ValueError("时钟标记需要两对 C3 和 D1s 边界")
    if any(not 0 <= x <= UINT32_MAX for x in (*c3_before, *c3_width)):
        raise ValueError("C3 时间戳超出 uint32")
    (lo0, hi0), (lo1, hi1) = d1_brackets
    if not 0 <= lo0 <= hi0 < lo1 <= hi1 < (1 << 64):
        raise ValueError("D1s 标记边界交叠或次序错误")
    dc = (c3_before[1] - c3_before[0]) & UINT32_MAX
    dlo, dhi = lo1 - hi0, hi1 - lo0
    if not (1_000_000 < dc < 2_400_000 and D1_HZ < dlo <= dhi < D1_HZ * 2.5):
        raise ValueError("时钟标记间隔与 1.75 秒采样窗口不符")
    # Each endpoint should be localized within one 8N1 character, even on a
    # board whose two oscillators disagree. This bounds timing quality only.
    if (max(c3_width) * UART_BAUD > 10_000_000 or
            max(hi0-lo0, hi1-lo1) * UART_BAUD > 10 * D1_HZ):
        raise ValueError("标记采样窗口超过一个 UART 字符")

    tick_per_us = D1_HZ / 1_000_000
    dmid = (dlo + dhi) / 2
    cmid = dc + (c3_width[1] - c3_width[0]) / 2
    ppm = (cmid * tick_per_us / dmid - 1) * 1e6
    # ±1 C3 timer tick for endpoint quantization and one UART bit per
    # marker for launch/receive phase mismatch, as in the board A/B test.
    slack = 2 * D1_HZ / UART_BAUD
    lower = ((dc - c3_width[0] - 1) * tick_per_us / (dhi + slack) - 1) * 1e6
    upper = ((dc + c3_width[1] + 1) * tick_per_us / (dlo - slack) - 1) * 1e6
    return {
        "c3_delta_us": dc, "d1_midpoint_ticks": dmid,
        "relative_ppm": round(ppm, 4),
        "conservative_ppm": [math.floor(lower*1000)/1000, math.ceil(upper*1000)/1000],
    }


def read_sample(transport, sample):
    token = sample["nonce"].encode()
    raw, brackets = transport.timed_exchange(b"\nCLOCK " + token + b"\n", 2.45)
    sample["d1_brackets_ticks"] = [list(pair) for pair in brackets]
    # The two binary marker bytes precede the receipt; startup chatter may
    # precede the first marker. A stale CLOCK line must never supply timestamps.
    receipt = re.fullmatch(rb"EPCLOCK1 " + token + rb" (\d{1,10}) (\d{1,10}) (\d{1,10}) (\d{1,10})\r?\n",
                           raw.rsplit(b"\xa6", 1)[-1])
    if raw.count(b"\xa6") != 2 or not receipt:
        sample["uart_tail_hex"] = raw[-192:].hex()
        raise ValueError("两次 UART 标记与本轮 CLOCK 回执不匹配")
    t0, w0, t1, w1 = map(int, receipt.groups())
    sample["c3_before_us"] = [t0, t1]
    sample["c3_write_width_us"] = [w0, w1]
    sample.update(calculate([t0, t1], [w0, w1], brackets))


def ping(transport, allow_reconnect):
    token = secrets.token_hex(8).encode()
    line = b"EPCPONG1 " + token + b" "
    data = b""
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        try:
            reply = transport.exchange(b"\nPING " + token + b"\n", .45)
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            if getattr(error, "error_bits", 0) == 2:
                reply = error.received
            elif allow_reconnect:
                allow_reconnect = False
                transport.reconnect_after_execute()
                continue
            else:
                raise
        data = (data + reply)[-2048:]
        if line in data:
            return
        time.sleep(.15)
    raise TimeoutError("时基测量前未收到 C3 RAM 本轮 PONG")


def run(transport, *, allow_reconnect=False, progress=None):
    evidence = {"reference": "D1s rdtime", "d1_nominal_hz": D1_HZ,
                "uart_baud": UART_BAUD, "requested_samples": SAMPLES, "samples": []}
    samples = evidence["samples"]
    try:
        ping(transport, allow_reconnect)
        if progress is not None:
            progress(0, SAMPLES)
        for index in range(SAMPLES):
            sample = {"nonce": secrets.token_hex(8)}
            samples.append(sample)
            read_sample(transport, sample)
            if progress is not None:
                progress(index + 1, SAMPLES)
    except ERRORS as error:
        evidence["error"] = str(error)
        valid = sum("relative_ppm" in sample for sample in samples)
        return 1, f"C3 相对 D1s 测量中断，完成 {valid}/{SAMPLES} 轮：{error}", evidence

    values = [sample["relative_ppm"] for sample in samples]
    central = median(values)
    # Coordinate-wise medians bound the median even when the rate changes
    # between rounds (e.g. while warming up).
    low = median(s["conservative_ppm"][0] for s in samples)
    high = median(s["conservative_ppm"][1] for s in samples)
    spread = max(values) - min(values)
    evidence.update(relative_ppm=central, spread_ppm=round(spread, 4),
                    conservative_ppm=[low, high])
    detail = (f"relative_ppm={central:+.3f} bounds=[{low:+.3f},{high:+.3f}] "
              f"spread_ppm={spread:.3f} n={len(samples)}")
    return 0, detail, evidence
