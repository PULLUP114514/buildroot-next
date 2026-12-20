import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import epntool
import epntool_packages as packages


class RetiredTest(unittest.TestCase):
    def test_interrupted_layer(self):
        with patch.object(packages, "UsbSession") as session:
            for item in ("pending", "pending.xyz", "pending.123456/..", "pending.12345;"):
                args = epntool.parser().parse_args(["package", "remove-retired", item, "--confirm"])
                with self.assertRaises(ValueError):
                    packages.retired(session, args)
            session.command.assert_not_called()
            item = "pending.aB012z"
            args = epntool.parser().parse_args(["package", "remove-retired", item])
            with self.assertRaisesRegex(ValueError, "--confirm"):
                packages.retired(session, args)
            args.confirm = True
            packages.retired(session, args)
            session.command.assert_called_with("rm -r /overlay/system/retired/" + item + " && sync")


class StandaloneAppTest(unittest.TestCase):
    def test_install_file_and_feed_outside_buildroot(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(epntool, "buildroot", side_effect=AssertionError):
            feed = Path(tmp)
            package = feed / "epass-demo-1-r0.eppk"
            package.write_bytes(b"demo")
            row = dict(id="demo", package="epass-demo", file=package.name,
                       sha256=hashlib.sha256(package.read_bytes()).hexdigest(),
                       compatibility=dict(platforms=["srgncity"], arch=["riscv64"], abi=[1]))
            (feed / "packages.json").write_text(json.dumps(dict(schema=3, platform="srgncity", arch="riscv64", abi=1, items=[row])))
            for argv in ([str(package)], ["demo", "--feed", tmp]):
                with self.subTest(argv=argv), patch.object(packages, "UsbSession") as usb, patch.object(packages, "catalog"):
                    client = usb.return_value.__enter__.return_value.client
                    client.package_command.side_effect = [b'{"stage":"/stage"}', b'{}', b'{"pending":false}']
                    epntool.main(["package", "install", *argv, "--scope", "app"])
                    client.file_put.assert_called_once_with(package, "/stage")
                    calls = [json.loads(call.args[0]) for call in client.package_command.call_args_list]
                    self.assertEqual([c["action"] for c in calls], ["prepare", "install", "poll"])
                    self.assertEqual(calls[1]["scope"], "app")
                    self.assertEqual(len({c["job"] for c in calls}), 1)


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.images = Path(tmp.name)
        feed = self.images / "packages"
        feed.mkdir()

        def emit(path, data):
            path.write_bytes(data)
            return dict(sha256=hashlib.sha256(data).hexdigest(), bytes=len(data))

        def manifest(path, value):
            return emit(path, json.dumps(value).encode())

        def package(name):
            file = f"epass-{name}-1-r0.eppk"
            return dict(id=name, package=f"epass-{name}", file=file, version="1-r0",
                        compatibility=dict(platforms=["srgncity"], arch=["riscv64"], abi=[1]), **emit(feed/file, name.encode()))

        metadata = manifest(feed/"packages.json", dict(schema=3,platform="srgncity", arch="riscv64", abi=1,
                           platform_package=package("platform"), items=[package("player"), package("drm-app")]))
        manifest(self.images/"release-manifest.json",
               dict(board="epass-next", platform="srgncity", packages=dict(metadata, abi=1), artifacts={"boot.itb": emit(self.images/"boot.itb", b"fit")}))
        (self.images/"ch32-touch.bin").write_bytes(b"component")
        self.archive = self.images/"release.zip"
        packages.bundle(self.images, self.archive)

    def test_only_images_and_catalogs_are_bundled(self):
        with zipfile.ZipFile(self.archive) as archive:
            self.assertEqual(sorted(archive.namelist()), ["boot.itb", "packages/packages.json", "release-manifest.json"])
            _, versions = packages.release_catalog(archive)
            self.assertEqual([r["package"] for r in versions], ["epass-player", "epass-drm-app"])
            self.assertEqual(archive.read("packages/packages.json"), (self.images/"packages/packages.json").read_bytes())
        for path in (self.images/"packages").glob("*.eppk"):
            path.unlink()
        packages.bundle(self.images, self.images/"without-feed.zip")

    def test_zip_is_read_only(self):
        with patch.object(packages, "UsbSession") as usb:
            for op in ("plan", "install", "upgrade", "repair"):
                args = epntool.parser().parse_args(["package", op, "player", "--feed", str(self.archive)])
                with self.assertRaisesRegex(ValueError, "独立 .eppk"):
                    packages.dispatch(args, self.images)
            usb.assert_not_called()
            args = epntool.parser().parse_args(["package", "check", "--feed", str(self.archive)])
            device = dict(abi=1, firmware={"model":"Arbitrary Name","platform":"srgncity","arch":"riscv64"},
                          items=[dict(scope="system", package="epass-player", version="0-r0", selected=True)])
            with patch.object(packages, "catalog", return_value=device), \
                 patch.object(packages.subprocess, "check_output", return_value=">"), patch("builtins.print") as out:
                packages.dispatch(args, self.images)
            row, = json.loads(out.call_args.args[0])["items"]
            self.assertEqual((row["current"], row["version"]), ("0-r0", "1-r0"))

    def test_damaged_payloads_refused_before_usb(self):
        for name in ("release-manifest.json", "packages/packages.json"):
            with self.subTest(name=name):
                bad = self.images/"bad.zip"
                with zipfile.ZipFile(self.archive) as archive, zipfile.ZipFile(bad, "w") as broken:
                    for item in archive.namelist():
                        broken.writestr(item, b"broken" if item == name else archive.read(item))
                args = epntool.parser().parse_args(["package","check","--feed",str(bad)])
                with patch.object(packages,"UsbSession") as usb, self.assertRaises(ValueError):
                    packages.dispatch(args,self.images)
                usb.assert_not_called()

    def test_do_not_overwrite_or_export_unverified_images(self):
        with self.assertRaises(ValueError):
            packages.bundle(self.images, self.archive)
        (self.images/"boot.itb").write_bytes(b"changed")
        output = self.images/"second.zip"
        with self.assertRaises(ValueError):
            packages.bundle(self.images,output)
        self.assertFalse(output.exists())
