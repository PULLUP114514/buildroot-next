"""用现有 Buildroot target、板级 DT 和独立 QC 内核制作 FEL 工位包。"""
import gzip
import hashlib
import json
import math
import os
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

SRC = Path(__file__).resolve().parent
OUT = Path(os.environ.get("BASE_DIR", SRC.parent / "output")).resolve()
HOST_ROOT = Path(os.environ.get("HOST_DIR", OUT / "host"))
HOST = HOST_ROOT / "bin"
TARGET = Path(os.environ.get("TARGET_DIR", OUT / "target"))
IMAGES = Path(os.environ.get("BINARIES_DIR", OUT / "images"))
STAGING = Path(os.environ.get("STAGING_DIR", OUT / "staging"))
CROSS = os.environ.get("EPASS_QC_TARGET_CROSS", str(HOST / "riscv64-linux-"))
SRGNBOOT = Path(os.environ.get("EPASS_QC_SRGNBOOT_DIR", SRC.parents[1] / "srgnboot"))
QC = OUT / "factory-qc"


def run(*args):
    env = os.environ.copy()
    # Parent Buildroot command-line variables (especially O=) are not inputs to sub-makes.
    for key in ("MAKEFLAGS", "MFLAGS", "MAKEOVERRIDES", "KBUILD_OUTPUT"):
        env.pop(key, None)
    subprocess.run(list(map(str, args)), env=env, check=True)


def source_dir(variable, pattern):
    if variable in os.environ:
        return Path(os.environ[variable])
    candidates = sorted((OUT / "build").glob(pattern))
    if len(candidates) != 1:
        raise ValueError(f"请通过 make epass-factory-qc 指定构建树中的 {variable}")
    return candidates[0]


def panel_dtb(work, linux, output):
    trees = SRC.parent / "board/rhodesisland/epass-next/devicetree/linux"
    dts = trees / "base/devicetree-srgncity.dts"
    expanded = work / dts.name
    run(CROSS + "cpp", "-nostdinc", "-undef", "-P", "-x", "assembler-with-cpp",
        "-I", linux / "include", "-I", linux / "arch/riscv/boot/dts", "-I", linux / "arch/riscv/boot/dts/allwinner",
        "-I", trees / "base", dts, "-o", expanded)
    run(HOST / "dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", output, expanded)
    parts = "/soc/spi@4026000/flash@0/partitions"
    children = subprocess.check_output([HOST / "fdtget", "-l", output, parts], text=True).splitlines()
    if not children:
        raise ValueError("QC DT 中没有 SPI NAND 分区")
    for child in children:
        run(HOST / "fdtput", output, parts + "/" + child, "read-only")


def installed_reference(reference):
    release = reference / "release-manifest.json"
    artifacts = json.loads(release.read_text())["artifacts"] if release.is_file() else None
    lines = []
    for name, image in (("opensbi", "opensbi.itb"), ("boot", "boot.itb"), ("rootfs", "rootfs.ubi")):
        data = (reference / image).read_bytes()
        size, digest = len(data), hashlib.sha256(data).hexdigest()
        if not size or (artifacts is not None and
                        (size, digest) != (artifacts[image]["bytes"], artifacts[image]["sha256"])):
            raise ValueError(f"{reference / image} 为空或与发布清单不符")
        lines.append(f"{name} {size} {digest}")
    return "\n".join(lines) + "\n"


def pack(work, kit):
    cc = CROSS + "gcc"
    run(cc, "-Os", "-Wall", "-Wextra", "-Werror", "-s", SRC / "input-test.c", "-o", work / "input-test")
    run(cc, "-Os", "-Wall", "-Wextra", "-Werror", "-s", SRC / "qc-spi.c", "-o", work / "qc-spi")
    inc = STAGING / "usr/include"
    codec_flags = shlex.split(subprocess.check_output([HOST / "pkg-config", "--cflags", "srgnvdec"], text=True))
    run(cc, "-Os", "-Wall", "-Wextra", "-Werror", "-s", *codec_flags,
        "-I" + str(inc / "libdrm"), "-I" + str(inc / "freetype2"), SRC / "qc-panel.c", SRC / "qc-video.c",
        "-lsrgnvdec", "-ldrm", "-lfreetype", "-lfaad", "-ltinyalsa", "-pthread", "-lm",
        "-o", work / "qc-panel")
    font = source_dir("EPASS_QC_FONT_DIR", "epass-fonts-*") / "original/SourceHanSansSC-Regular.otf"
    run(HOST / "pyftsubset", font, "--text-file=" + str(SRC / "qc-panel.c"), "--unicodes=U+0020-007E",
        "--output-file=" + str(work / "qc-font.otf"))
    with wave.open(str(work / "tone.wav"), "wb") as tone:
        tone.setparams((2, 2, 16000, 0, "NONE", ""))
        for channel, freq in enumerate((440, 880)):
            frames = bytearray()
            for i in range(16000):
                sample = round(2100 * math.sin(2 * math.pi * freq * i / 16000))
                frames.extend(struct.pack("<hh", 0 if channel else sample, sample if channel else 0))
            tone.writeframes(frames)

    lines = [f"dir /{d} 755 0 0" for d in ("bin", "usr", "usr/bin", "lib", "dev", "sys", "proc", "tmp")]
    lines += ["nod /dev/console 600 0 0 c 5 1", "slink /bin/sh busybox 777 0 0",
              "slink /lib/ld-musl-riscv64.so.1 libc.so 777 0 0"]
    files = {"init": SRC / "init", "qc-session": SRC / "qc-session", "qc-bmc": SRC / "qc-bmc", "input-test": work / "input-test",
             "tone.wav": work / "tone.wav", "bin/busybox": TARGET / "bin/busybox", "lib/libc.so": TARGET / "lib/libc.so"}
    for name in ("modetest", "tinypcminfo", "tinyplay", "epnbmc"):
        files[f"usr/bin/{name}"] = TARGET / "usr/bin" / name
    files["usr/bin/nanddump"] = TARGET / "usr/sbin/nanddump"
    files["qc-auto"] = SRC / "qc-auto"
    files["qc-exit"] = SRC / "qc-exit"
    files["qc-park"] = SRC / "qc-park"
    files["video.mp4"] = SRC / "video.mp4"
    for name in ("qc-panel", "qc-font.otf", "qc-spi"):
        files[name] = work / name
    reference_dir = os.environ.get("EPASS_QC_REFERENCE_DIR")
    if reference_dir:
        (kit / "installed.sha256").write_text(installed_reference(Path(reference_dir)))
        files["installed"] = kit / "installed.sha256"
    else:
        print("未指定 EPASS_QC_REFERENCE_DIR；本包不附带已安装镜像校验基准。")
    for lib in ("libtinyalsa.so.2", "libdrm.so.2", "libfaad.so.2", "libfreetype.so.6", "libpng16.so.16", "libz.so.1"):
        files[f"lib/{lib}"] = TARGET / "usr/lib" / lib
    for dst, src in files.items():
        if src.is_relative_to(TARGET):
            stripped = work / "stripped" / dst
            stripped.parent.mkdir(parents=True, exist_ok=True)
            run(CROSS + "strip", "--strip-unneeded", "-o", stripped, src)
            src = stripped
        lines.append(f"file /{dst} {src.resolve()} 755 0 0")
    manifest = work / "cpio.list"
    manifest.write_text("\n".join(lines) + "\n")
    cpio = subprocess.check_output([QC / "gen_init_cpio", manifest])
    initrd = gzip.compress(cpio, mtime=0)
    (kit / "root.cpio.gz").write_bytes(initrd)
    dt = kit / "qc.dtb"
    panel_dtb(work, source_dir("EPASS_QC_LINUX_DIR", "linux-[0-9]*"), dt)
    run(HOST / "fdtput", "-t", "s", dt, "/chosen", "bootargs",
        "earlycon=sbi console=ttyS3,115200n8 clk_ignore_unused pd_ignore_unused cma=0 "
        "rdinit=/init panic=0 epass_qc_ui=0 epass_qc_hash=0 epass_qc_sid=" + "X" * 32)
    for name in ("bmc", "battery", "ble", "xtal_ppm", "bmc_uart", "charger", "touch_ram"):
        run(HOST / "fdtput", "-t", "s", dt, "/chosen", "epass,qc-" + name, ("QC_" + name).ljust(224, "_"))
    # Only the injector turns this placeholder into Linux's /chosen/rng-seed.
    run(HOST / "fdtput", "-t", "bx", dt, "/chosen", "qcr-seed",
        *(f"{b:02x}" for b in b"EPASS_QC_SEED".ljust(32, b"_")))
    # Keep initrd above srgnboot's INFLATE_ARENA (0x42a00000..0x42a10000).
    for prop, addr in (("start", 0x42b00000), ("end", 0x42b00000 + len(initrd))):
        run(HOST / "fdtput", "-t", "x", dt, "/chosen", "linux,initrd-" + prop, f"{addr:x}")
    # Match the normal srgnboot handoff space for OpenSBI's DT fixups.
    padded = bytearray(dt.read_bytes()) + bytearray(65536)
    struct.pack_into(">I", padded, 4, len(padded))
    dt.write_bytes(padded)
    loader = QC / "srgnboot-ddr"
    run("make", "-C", SRGNBOOT, "OUT_DIR=" + str(loader),
        "EXTRA_CPPFLAGS=-DSRGNBOOT_QC_DDR", "HOST_DIR=" + str(HOST_ROOT),
        "CROSS_COMPILE=" + CROSS, "BUILD_DIR=" + str(OUT / "build"), "IMAGES_DIR=" + str(IMAGES),
        "PYTHON=" + sys.executable)
    spl = bytearray((loader / "srgnboot.bin").read_bytes())
    if spl[4:12] != b"eGON.BT0":
        raise ValueError("srgnboot 头无效")
    spl[4:12] = b"eGON.FEL"
    (kit / "ddr.bin").write_bytes(spl)
    shutil.copyfile(IMAGES / "fw_dynamic.bin", kit / "fw_dynamic.bin")
    touch_src = source_dir("EPASS_QC_TOUCH_DIR", "ch32-touch-firmware-custom")
    run("sh", SRC / "build-touch-ram.sh", SRC.parent, OUT, touch_src, work / "touch")
    shutil.copyfile(work / "touch/touch-ram.bin", kit / "touch-ram.bin")
    run("make", "-C", SRC / "fel-uart", "CROSS_COMPILE=" + CROSS, "OUT_DIR=" + str(work / "uart"))
    shutil.copyfile(work / "uart/fel-uart.bin", kit / "fel-uart.bin")
    run(sys.executable, SRC / "c3-ram/build.py", "--host-dir", HOST_ROOT,
        "--build-dir", QC / "c3-build", "--output", kit / "c3-qc.bin")
    run(sys.executable, SRC / "c3-ram/build.py", "--ble", "--host-dir", HOST_ROOT,
        "--build-dir", QC / "c3-ble-build", "--output", kit / "c3-ble.bin")
    shutil.copyfile(SRC / "fel_uart.py", kit / "fel_uart.py")
    shutil.copyfile(SRC / "c3-ram/loader.py", kit / "c3_loader.py")
    shutil.copyfile(SRC / "c3-ram/ble.py", kit / "c3_ble.py")
    shutil.copyfile(SRC / "c3-ram/timebase.py", kit / "c3_timebase.py")
    (kit / "Image.gz").write_bytes(gzip.compress((QC / "Image").read_bytes(), compresslevel=6, mtime=0))
    shutil.copyfile(SRC / "qc.py", kit / "qc.py")
    shutil.copyfile(SRC / "README.md", kit / "README.md")
    hashes = [f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}" for p in sorted(kit.iterdir())]
    (kit / "SHA256SUMS").write_text("\n".join(hashes) + "\n")


if __name__ == "__main__":
    QC.mkdir(exist_ok=True)
    run("sh", SRC / "build-kernel.sh")
    with tempfile.TemporaryDirectory(dir=QC) as directory:
        work = Path(directory)
        kit = work / "epass-srgncity-qc"
        kit.mkdir()
        pack(work, kit)
        shutil.copytree(kit, QC / kit.name, dirs_exist_ok=True)
        for obsolete in ("qc-bmc", "installed.sha256", "Image"):
            if not (kit / obsolete).exists():
                (QC / kit.name / obsolete).unlink(missing_ok=True)
        shutil.make_archive(str(work / kit.name), "zip", work, kit.name)
        (work / (kit.name + ".zip")).replace(QC / (kit.name + ".zip"))
    print(QC / "epass-srgncity-qc.zip")
