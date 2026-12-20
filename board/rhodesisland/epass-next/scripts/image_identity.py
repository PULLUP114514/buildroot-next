"""Bind the root tree, mkfs.ubifs output, UBI volume and assembled boot image."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import tempfile


RECORD = "epass-image-identity.json"
IMAGES = {"rootfs.ubi": 28 << 20, "boot.itb": 10 << 20}


def fingerprint(path):
    if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size <= IMAGES.get(path.name, 28 << 20):
        raise ValueError(f"missing, empty or oversized image: {path.name}")
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def root_id(images):
    value = (images / "packages/rootfs-id").read_text().strip()
    if not re.fullmatch("[a-f0-9]{64}", value):
        raise ValueError("invalid rootfs-id")
    return value


def load(images):
    record = json.loads((images / RECORD).read_bytes())
    if record.get("rootfs_id") != root_id(images):
        raise ValueError("rootfs-id changed since mkfs.ubifs")
    return record


def volume_digest(path):
    # This board's ubinize.cfg has one dynamic volume, ID 0. Verify its
    # actual payload, even if a stale UBI file was left under the right name.
    result = hashlib.sha256()
    count = 0
    with path.open("rb") as f:
        for block in iter(lambda: f.read(0x20000), b""):
            if len(block) != 0x20000 or block[:4] != b"UBI#":
                raise ValueError("invalid UBI eraseblock")
            vid, offset = struct.unpack_from(">II", block, 16)
            if (vid, offset) != (2048, 4096) or block[vid:vid+4] != b"UBI!":
                raise ValueError("wrong UBI geometry")
            volume, index = struct.unpack_from(">II", block, vid + 8)
            if volume == 0x7fffefff:  # UBI layout volume
                continue
            if volume != 0 or index != count:
                raise ValueError("unexpected UBI volume or block order")
            result.update(block[offset:])
            count += 1
    if not count:
        raise ValueError("empty rootfs volume")
    return result.hexdigest()


def record_image(images, stage, source_id=None):
    if stage == "ubifs":
        identity = root_id(images)
        if source_id.read_text().strip() != identity:
            raise ValueError("root tree and package rootfs-id differ")
        record = {"rootfs_id": identity, "rootfs.ubifs": fingerprint(images / "rootfs.ubifs")}
    else:
        record = load(images)
        if stage == "ubi":
            record.pop("boot.itb", None)
            record["rootfs.ubi"] = fingerprint(images / "rootfs.ubi")
            if volume_digest(images / "rootfs.ubi") != record.get("rootfs.ubifs"):
                raise ValueError("rootfs.ubi does not contain this build's UBIFS")
        else:
            if record.get("rootfs.ubi") != fingerprint(images / "rootfs.ubi"):
                raise ValueError("rootfs.ubi changed since ubinize")
            record["boot.itb"] = fingerprint(images / "boot.itb")
    with tempfile.NamedTemporaryFile(mode="w", dir=images, delete=False) as tmp:
        json.dump(record, tmp, sort_keys=True)
        tmp.write("\n")
    Path(tmp.name).replace(images / RECORD)


def verify(images, artifacts):
    record = load(images)
    for name in IMAGES:
        if record.get(name) != artifacts[name]["sha256"]:
            raise ValueError(f"{name} does not match the built root filesystem")
    return record["rootfs_id"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", choices=("ubifs", "ubi", "boot"))
    parser.add_argument("images", type=Path)
    parser.add_argument("source_id", type=Path, nargs="?")
    args = parser.parse_args()
    record_image(args.images, args.stage, args.source_id)
