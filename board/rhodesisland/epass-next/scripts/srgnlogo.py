#!/usr/bin/env python3
"""Encode the R0.5 boot Logo as a gzipped ARGB8888 palette and C8 scanout."""

import argparse
from array import array
import gzip
import io
from pathlib import Path
import struct
import sys
import zlib


WIDTH, HEIGHT = 480, 480
PALETTE_BYTES = 256 * 4
PIXELS = WIDTH * HEIGHT
RAW_BYTES = PALETTE_BYTES + PIXELS
MAX_BYTES = 64 * 1024


def unpack_gzip(data, expected):
    decoder = zlib.decompressobj(wbits=31)
    try:
        raw = decoder.decompress(data, expected + 1)
    except zlib.error as error:
        raise ValueError(f"gzip 校验失败：{error}") from error
    if len(raw) != expected or not decoder.eof or decoder.unused_data:
        raise ValueError(f"需要一个完整的 gzip 成员，展开长度应为 {expected} 字节")
    return raw


def read_asset(path):
    with path.open("rb") as src:
        data = src.read(MAX_BYTES + 1)
    if len(data) > MAX_BYTES:
        raise ValueError("Logo 压缩数据超过 65536 字节")
    raw = unpack_gzip(data, RAW_BYTES)
    if raw[3:PALETTE_BYTES:4] != bytes([255]) * 256:
        raise ValueError("调色板的 256 个 ARGB8888 颜色均须完全不透明")
    return data


def pack(colors, indices):
    if len(indices) != PIXELS or not 1 <= len(colors) <= 256:
        raise ValueError("C8 启动图需要 480×480 个索引及最多 256 项调色板")
    palette = tuple(colors) + (0xff000000,) * (256 - len(colors))
    raw = struct.pack("<256I", *palette) + indices
    output = io.BytesIO()
    with gzip.GzipFile(fileobj=output, mode="wb", compresslevel=9, mtime=0) as gz:
        gz.write(raw)
    return output.getvalue()


def from_rgb565(path):
    data = path.read_bytes()
    if len(data) != PIXELS * 2 and data.startswith(b"\x1f\x8b"):
        data = unpack_gzip(data, PIXELS * 2)
    if len(data) != PIXELS * 2:
        raise ValueError("需要 480×480 小端 RGB565 数据")
    pixels = array("H")
    pixels.frombytes(data)
    if sys.byteorder != "little":
        pixels.byteswap()
    ids = {}
    colors = []
    indices = bytearray(PIXELS)
    for i, value in enumerate(pixels):
        if value not in ids:
            if len(ids) == 256:
                raise ValueError("RGB565 原图超过 256 色，无法无损转换为 C8")
            r, g, b = value >> 11, (value >> 5) & 63, value & 31
            r, g, b = (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)
            ids[value] = len(colors)
            colors.append(0xff000000 | r << 16 | g << 8 | b)
        indices[i] = ids[value]
    return fit_budget(pack(colors, indices), MAX_BYTES)


def fit_budget(data, max_bytes):
    if len(data) > max_bytes:
        raise ValueError(f"当前预算可容纳 {max_bytes} 字节，Logo 需要 {len(data)} 字节")
    return data


def budget_option(parser):
    parser.add_argument("--max-bytes", type=int, default=MAX_BYTES,
                        help="gzip 字节上限（默认 65536）")


def from_image(path, colors, max_bytes=MAX_BYTES):
    return optimize_image(path, colors, max_bytes)[0]


def optimize_image(path, colors, max_bytes):
    from PIL import Image, ImageChops, ImageOps

    if not 2 <= colors <= 256:
        raise ValueError("颜色数应为 2 到 256")
    if not 0 <= max_bytes <= MAX_BYTES:
        raise ValueError(f"Logo 容量须在 0 到 {MAX_BYTES} 字节之间")
    with Image.open(path) as image:
        image = ImageOps.exif_transpose(image).convert("RGBA")
        image.thumbnail((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
    canvas = Image.new("RGB", (WIDTH, HEIGHT))
    offset = ((WIDTH - image.width) // 2, (HEIGHT - image.height) // 2)
    canvas.paste(image, offset, image.getchannel("A"))
    color_limits = (colors, *(c for c in (128, 64, 32, 16, 8, 4, 2) if c < colors))
    best = None
    for side in (480, 240, 160, 120, 80, 60, 30, 15, 1):
        reduced = canvas.resize((side, side), Image.Resampling.BOX)
        for limit in color_limits if side > 1 else (1,):
            indexed = reduced.quantize(limit, method=Image.Quantize.MEDIANCUT,
                                       dither=Image.Dither.NONE)
            rgb = indexed.getpalette("RGB")
            palette = [0xff000000 | (r << 16) | (g << 8) | b
                       for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3])]
            scanout = indexed.resize((WIDTH, HEIGHT), Image.Resampling.NEAREST)
            data = pack(palette, scanout.tobytes())
            if len(data) > max_bytes:
                continue
            delta = ImageChops.difference(canvas, scanout.convert("RGB"))
            error = sum(count * (i % 256) ** 2 for i, count in enumerate(delta.histogram()))
            result = (data, len(indexed.getcolors()), side)
            if error == 0:
                return result
            rating = (error, -side, len(data))
            if best is None or rating < best[0]:
                best = (rating, result)
    if best is not None:
        return best[1]
    return fit_budget(pack([0xff000000], bytes(PIXELS)), max_bytes), 1, 1


def encoding_options(parser):
    parser.add_argument("input", type=Path)
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--rgb565", action="store_true", help="无损转码 480×480 的 RGB565 LE 或其 gzip")
    options.add_argument("--colors", type=int, help="一般图片量化颜色数，默认 256")


def encode(args):
    if not 0 <= args.max_bytes <= MAX_BYTES:
        raise ValueError(f"--max-bytes 须在 0 到 {MAX_BYTES} 之间")
    if args.rgb565:
        asset = fit_budget(from_rgb565(args.input), args.max_bytes)
        details = ""
    else:
        asset, colors, side = optimize_image(args.input, args.colors if args.colors is not None else 256,
                                            args.max_bytes)
        details = f"，{colors} 色，{side}×{side} 采样"
    args.output.write_bytes(asset)
    print(f"{args.output}  {len(asset)} B{details}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    command = parser.add_subparsers(required=True).add_parser("encode")
    encoding_options(command)
    budget_option(command)
    command.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        encode(args)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
