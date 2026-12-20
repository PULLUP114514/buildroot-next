"""Compile numeric Pinyin buckets for the read-only ePass dictionary."""
from collections import defaultdict
from pathlib import Path
import struct
import sys

from fontTools.ttLib import TTFont


def build(source, glossary, font, output):
    cmap = TTFont(font).getBestCmap()
    digits = str.maketrans("abcdefghijklmnopqrstuvwxyz", "22233344455566677778889999")
    full, short, singles, game, aliases = (defaultdict(list) for _ in range(5))
    words = set()
    chars = set()
    for line in source.read_text(encoding="utf8").splitlines():
        if "\t" not in line or line.startswith("#"):
            continue
        word, spelling, weight = line.split("\t")
        if not all(ord(c) in cmap and ord(c) <= 65535 for c in word):
            continue
        if len(word) == 1:
            chars.add((int(weight), word, spelling))
        else:
            words.add((int(weight), word, spelling))

    def codes(spelling):
        parts = spelling.translate(digits).split()
        key = "".join(parts)
        if not 1 <= len(key) <= 23 or not set(key) <= set("23456789"):
            raise ValueError(spelling)
        return key, "".join(p[0] for p in parts)

    for _, word, spelling in sorted(chars, reverse=True):
        singles[codes(spelling)[0]].append(word)
    for _, word, spelling in sorted(words, reverse=True):
        key, initials = codes(spelling)
        full[key].append(word)
        if len(short[initials]) < 8 and word not in short[initials]:
            short[initials].append(word)
    names = set()
    for line in glossary.read_text(encoding="utf8").splitlines():
        if not line or line.startswith("#"):
            continue
        word, spelling = line.split("\t")
        if not all(ord(c) in cmap for c in word):
            raise ValueError(f"missing glyph: {word}")
        names.add(word)
        key, initials = codes(spelling)
        game[key].append(word)
        if len(word) > 1:
            aliases[initials].append(word)

    # Length and first two digits select a small contiguous binary-search table.
    buckets = [[] for _ in range(23 * 64)]
    for key in sorted(set().union(full, short, singles, game, aliases)):
        prefix = int(key[0]) - 2
        if len(key) > 1:
            prefix = prefix * 8 + int(key[1]) - 2
        suffix = 0
        for digit in key[2:]:
            suffix = suffix * 8 + int(digit) - 2
        letters = singles[key]
        ordered = (game[key] + full[key] + letters[:4] + aliases[key] +
                   short[key] + letters[4:48])
        candidates = list(dict.fromkeys(ordered))
        if len(candidates) > 255:
            raise ValueError(key)
        payload = bytearray([len(candidates)])
        for word in candidates:
            if len(word.encode()) >= 32:
                raise ValueError(word)
            payload.append(len(word))
            payload.extend(word.encode("utf-16le"))
        width = (3 * max(0, len(key) - 2) + 7) // 8
        buckets[(len(key)-1)*64 + prefix].append((suffix.to_bytes(width, "big"), payload))

    index = bytearray(8 + 4 * (len(buckets) + 1))
    data = bytearray()
    for i, bucket in enumerate(buckets):
        struct.pack_into("<I", index, 8 + 4*i, len(index))
        for suffix, payload in bucket:
            index.extend(suffix)
            index.extend(len(data).to_bytes(3, "little"))
            data.extend(payload)
    struct.pack_into("<I", index, 8 + 4*len(buckets), len(index))
    struct.pack_into("<4sI", index, 0, b"EPI1", len(index)+len(data))
    output.write_bytes(index + data)
    print(f"{len({w for _, w, _ in words})} phrases, {len(names)} game/project terms, {len(index)+len(data)} bytes")


if __name__ == "__main__":
    build(*map(Path, sys.argv[1:]))
