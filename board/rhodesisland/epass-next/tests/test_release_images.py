"""Build two real UBIFS/UBI fixtures and try publishing mixed and partial releases."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile


BOARD = Path(__file__).resolve().parents[1]
ROOT = BOARD.parents[2]
SCRIPTS = BOARD / "scripts"
sys.path[:0] = [str(ROOT / "package/epntool"), str(SCRIPTS)]
import epntool_packages as packages
import epntool_repository as repository
import image_identity

SPEC = importlib.util.spec_from_file_location("release", SCRIPTS / "release-manifest.py")
release = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(release)
CONFIG = "BR2_PACKAGE_EPASS_PACKAGES=y"


def build_images(work, version):
    images = work / version
    feed = images / "packages"
    tree = images / "tree/usr/lib/epass"
    feed.mkdir(parents=True)
    tree.mkdir(parents=True)
    for path in (tree, feed):
        (path / "rootfs-id").write_text(version * 64 + "\n")
    (feed / "platform.eppk").write_bytes(b"component")
    platform = dict(file="platform.eppk", sha256=hashlib.sha256(b"component").hexdigest())
    index = dict(schema=3, platform="srgncity", arch="riscv64", abi=1,
                 platform_package=platform, items=[])
    (feed / "packages.json").write_text(json.dumps(index))
    (images / "boot.itb").write_bytes(b"boot-" + version.encode())
    (images / "boot-logo.c8.gz").write_bytes(b"logo")
    (images / "ubinize.cfg").write_text((BOARD / "ubinize.cfg").read_text().replace(
        "BR2_ROOTFS_UBIFS_PATH", str(images / "rootfs.ubifs")))
    # Exercise registered hooks with the same board NAND geometry as Buildroot.
    (images / "Makefile").write_text(f"""TOPDIR := {ROOT}
BINARIES_DIR := {images}
ROOTFS_UBIFS_DIR := {images}
TARGET_DIR := {images}/tree
BR2_PACKAGE_EPASS_PACKAGES := y
include $(TOPDIR)/package/epass-packages/epass-packages.mk
all:
\t$(call $(ROOTFS_UBIFS_PRE_GEN_HOOKS))
\t$(TOPDIR)/output/host/sbin/mkfs.ubifs -d $(TARGET_DIR) -e 0x1f000 -c 198 -m 0x800 -x lzo -o rootfs.ubifs
\t$(call $(ROOTFS_UBIFS_POST_GEN_HOOKS))
\t$(TOPDIR)/output/host/sbin/ubinize -m 2048 -p 0x20000 -s 2048 -o rootfs.ubi ubinize.cfg
\t$(call $(ROOTFS_UBI_POST_GEN_HOOKS))
\tpython3 $(EPASS_IMAGE_IDENTITY) boot $(BINARIES_DIR)
""")
    subprocess.run(["make", "-s", "-j2"], cwd=images, check=True)
    return images


class ReleaseImageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.old = build_images(cls.work, "a")
        cls.images = build_images(cls.work, "b")

    def test_release(self):
        header = release.generate(self.images, CONFIG)
        (self.images / "release-manifest.json").write_text(json.dumps(header))
        output = self.work / "release.zip"
        packages.bundle(self.images, output)
        manifest = dict(firmware=[])
        repository.add_firmware(self.work, manifest, output, "1.2")
        row, = manifest["firmware"]
        self.assertEqual(set(row["targets"]), {"boot", "rootfs"})
        self.assertEqual(row["rootfs"], "b" * 64)
        self.assertEqual((self.work / row["artifact"]["path"]).read_bytes(), output.read_bytes())

    def test_changed_ubi_payload(self):
        target = self.images / "rootfs.ubi"
        saved = target.read_bytes()
        try:
            target.write_bytes((self.old / target.name).read_bytes())
            with self.assertRaisesRegex(ValueError, "UBIFS"):
                image_identity.record_image(self.images, "ubi")
        finally:
            target.write_bytes(saved)

    def test_missing_or_inconsistent_build_record(self):
        source_id = self.old / "tree/usr/lib/epass/rootfs-id"
        with self.assertRaisesRegex(ValueError, "root tree"):
            image_identity.record_image(self.images, "ubifs", source_id)
        target = self.images / image_identity.RECORD
        saved = target.read_bytes()
        try:
            target.unlink()
            with self.assertRaises(FileNotFoundError):
                release.generate(self.images, CONFIG)
            target.write_bytes((self.old / target.name).read_bytes())
            with self.assertRaisesRegex(ValueError, "rootfs-id changed"):
                release.generate(self.images, CONFIG)
        finally:
            target.write_bytes(saved)

    def test_read_legacy_zip_and_check_selected_target(self):
        header = release.generate(self.images, CONFIG)
        for name in image_identity.IMAGES:
            header["artifacts"][name].pop("rootfs_id")
        output = self.work / "legacy.zip"
        (self.images / "release-manifest.json").write_text(json.dumps(header))
        with zipfile.ZipFile(output, "w") as archive:
            for name in (*header["artifacts"], "release-manifest.json", "packages/packages.json"):
                archive.write(self.images / name, name)
        with zipfile.ZipFile(output) as archive:
            self.assertEqual(packages.release_catalog(archive)[0], header)
        with self.assertRaises(ValueError):
            repository.add_firmware(self.work, dict(firmware=[]), output, "1.1")
        target = self.images / "rootfs.ubi"
        saved = target.read_bytes()
        try:
            target.unlink()
            packages.verify_release(self.images, [self.images / "boot.itb"])
            with self.assertRaises(ValueError):
                packages.bundle(self.images, self.work / "partial.zip")
        finally:
            target.write_bytes(saved)

    def test_mixed_images(self):
        for name in ("rootfs.ubi", "boot.itb", "packages/rootfs-id"):
            target = self.images / name
            saved = target.read_bytes()
            try:
                for mode in ("missing", "empty", "old"):
                    with self.subTest(name=name, mode=mode):
                        if mode == "missing":
                            target.unlink()
                        else:
                            target.write_bytes(b"" if mode == "empty" else (self.old / name).read_bytes())
                        with self.assertRaises((ValueError, FileNotFoundError)):
                            release.generate(self.images, CONFIG)
            finally:
                target.write_bytes(saved)

    def test_tampered_manifests(self):
        output = self.work / "invalid.zip"
        for name in ("rootfs.ubi", "boot.itb"):
            for mode in ("missing", "old", "empty", "wrong-target", "no-binding", "partial"):
                with self.subTest(name=name, mode=mode):
                    header = release.generate(self.images, CONFIG)
                    artifacts = header["artifacts"]
                    row = artifacts[name]
                    if mode == "missing":
                        del artifacts[name]
                    elif mode == "old":
                        row["rootfs_id"] = "a" * 64
                    elif mode == "empty":
                        row.update(bytes=0, sha256=hashlib.sha256(b"").hexdigest())
                    elif mode == "wrong-target":
                        row["ota_target"] = "opensbi"
                    elif mode == "no-binding":
                        row.pop("rootfs_id")
                    else:
                        header["default_ota_targets"] = ["boot"]
                    (self.images / "release-manifest.json").write_text(json.dumps(header))
                    with self.assertRaises(ValueError):
                        packages.bundle(self.images, output)
                    self.assertFalse(output.exists())
                    with zipfile.ZipFile(output, "w") as z:
                        for path in (*artifacts, "release-manifest.json", "packages/packages.json"):
                            data = (self.images / path).read_bytes()
                            z.writestr(path, b"" if path == name and mode == "empty" else data)
                    manifest = dict(firmware=[])
                    with self.assertRaises(ValueError):
                        repository.add_firmware(self.work, manifest, output, "1.3")
                    self.assertFalse(manifest["firmware"])
                    output.unlink()


if __name__ == "__main__":
    unittest.main()
