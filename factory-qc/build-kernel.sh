#!/bin/sh
set -eu
br=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
base=${BASE_DIR:-$br/output}
qc="$base/factory-qc"
mkdir -p "$qc"
if [ -n "${EPASS_QC_LINUX_DIR:-}" ]; then
    set -- "$EPASS_QC_LINUX_DIR"
else
    set -- "$base"/build/linux-[0-9]*/
fi
[ "$#" = 1 ] && [ -s "$1/.config" ] || { echo "需要唯一的已构建板级 Linux" >&2; exit 1; }
[ -s "$1/arch/riscv/boot/Image" ] || { echo "缺少发布内核 Image" >&2; exit 1; }
if [ -x "$qc/gen_init_cpio" ] && [ "$qc/Image" -nt "$1/.config" ] && [ "$qc/Image" -nt "$1/arch/riscv/boot/Image" ] && [ "$qc/Image" -nt "$0" ]; then
    exit 0
fi
work=$(mktemp -d "$qc/linux.XXXXXX")
trap 'rm -rf "$work"' EXIT
# QC 需要外部 initramfs，量产内核配置保持独立。
cp -a --reflink=auto "$1/." "$work/"
cd "$work"
scripts/config -e BLK_DEV_INITRD -e RD_GZIP -e SPI_SPIDEV
unset MAKEFLAGS MAKEOVERRIDES MFLAGS KBUILD_OUTPUT KCONFIG_CONFIG
export ARCH=riscv CROSS_COMPILE="${EPASS_QC_TARGET_CROSS:-${HOST_DIR:-$base/host}/bin/riscv64-buildroot-linux-musl-}"
make olddefconfig
make -j"${JOBS:-$(nproc)}" Image
mv usr/gen_init_cpio "$qc/gen_init_cpio"
mv arch/riscv/boot/Image "$qc/Image"
