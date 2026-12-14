#!/bin/sh
# Assemble the flashable pieces for the Arknights ePass Next (D1s).
#
# Layout must match the partition tables in BOTH sun20i-d1s-epass-next.dts
# files (Linux and U-Boot); nothing checks that they agree.
#
#   0x0000000  boot0    256K  reserved; BROM reads srgnboot from the BMC
#   0x0040000  opensbi    1M  opensbi.itb (OpenSBI fw_dynamic)
#   0x0140000  boot      10M  dtbs.itb in a 1M slot, then kernel.itb
#   0x0B40000  rootfs    28M  ubi0, one 24M read-only volume (overlay lower)
#   0x2740000  data    88.75M  ubi1, rootfs_data (overlay upper + work)
#
# data is left erased on purpose: preinit builds its UBI device and volume on
# first boot, which is what lets a full reflash keep the user's data.
set -e

BOARD_DIR="$(dirname "$0")"
BINARIES_DIR="${BINARIES_DIR:-$1}"
KDIR="${2:?missing Buildroot Linux source directory}"

cmp "${KDIR}/drivers/input/misc/ch32_touch_protocol.h" \
	"${BOARD_DIR}/src/touch_protocol.h"

OPENSBI_OFF=$((0x40000))
BOOT_OFF=$((0x140000))
# dtbs.itb sits at the front of the boot partition in a slot of its own, and
# kernel.itb follows it. Same arrangement as the prev-generation boards, which
# is what the flasher already knows how to produce.
DTBS_SLOT=$((0x100000))
ROOTFS_OFF=$((0xb40000))
DATA_OFF=$((0x2740000))
FLASH_SIZE=$((128 * 1024 * 1024))

need() {
	if [ ! -f "$1" ]; then
		echo "post-image: missing $1" >&2
		exit 1
	fi
}

need "${BINARIES_DIR}/srgnboot.bin"
need "${BINARIES_DIR}/fw_dynamic.bin"
need "${BINARIES_DIR}/u-boot.itb"
need "${BINARIES_DIR}/Image"

python3 "${BOARD_DIR}/scripts/srgnlogo.py" encode --rgb565 \
	"${BOARD_DIR}/logo/boot-logo-480.rgb565.gz" "${BINARIES_DIR}/boot-logo.c8.gz.tmp"
mv -f "${BINARIES_DIR}/boot-logo.c8.gz.tmp" "${BINARIES_DIR}/boot-logo.c8.gz"

DTB="${BINARIES_DIR}/sun20i-d1s-epass-next.dtb"
need "$DTB"

# Nothing may run over into the next partition. Checking here turns a layout
# mistake into a build failure instead of a device that boots halfway.
fits() {
	sz=$(stat -c %s "$1")
	if [ "$sz" -gt "$3" ]; then
		echo "post-image: $2 is ${sz} bytes but only $3 fit" >&2
		exit 1
	fi
}

# The kernel goes into flash as a FIT holding a gzipped Image. RISC-V has no
# self-decompressing image and booti will not take a compressed one, so the
# container has to do it -- bootm inflates on the way in. Worth roughly 44% of
# the slot. The raw Image stays in images/ because the FEL path pushes it
# straight to DRAM.
MKIMAGE="${HOST_DIR}/bin/mkimage"
[ -x "$MKIMAGE" ] || MKIMAGE=mkimage
cp "${BOARD_DIR}/opensbi.its" "${BINARIES_DIR}/opensbi.its"
(cd "$BINARIES_DIR" && PATH="${HOST_DIR}/bin:$PATH" \
	"$MKIMAGE" -f opensbi.its opensbi.itb > /dev/null)
rm -f "${BINARIES_DIR}/opensbi.its"
gzip -9 -c "${BINARIES_DIR}/Image" > "${BINARIES_DIR}/Image.gz"
# dtc resolves /incbin/ against the directory holding the .its, so the .its
# has to sit next to its payloads. mkimage shells out to dtc by name, hence
# the PATH.
cp "${BOARD_DIR}/kernel.its" "${BINARIES_DIR}/kernel.its"
(cd "$BINARIES_DIR" && PATH="${HOST_DIR}/bin:$PATH" \
	"$MKIMAGE" -f kernel.its kernel.itb > /dev/null)
rm -f "${BINARIES_DIR}/Image.gz" "${BINARIES_DIR}/kernel.its"
echo "post-image: kernel.itb $(stat -c %s "${BINARIES_DIR}/kernel.itb") bytes (Image was $(stat -c %s "${BINARIES_DIR}/Image"))"

# Keep DT symbols for the framebuffer handoff applied by srgnboot.
BINARIES_DIR="$BINARIES_DIR" HOST_DIR="$HOST_DIR" \
	sh "${BOARD_DIR}/scripts/mkdt.sh" "$KDIR"

need "${BINARIES_DIR}/dtbs.itb"
fits "${BINARIES_DIR}/dtbs.itb" "dtbs slot" "$DTBS_SLOT"

# boot.itb is what the flasher writes: the dtbs bundle padded out to its slot,
# then the kernel. One partition, one image, one DFU alt setting.
BOOTIMG="${BINARIES_DIR}/boot.itb"
rm -f "$BOOTIMG"
tr '\0' '\377' < /dev/zero 2>/dev/null | dd of="$BOOTIMG" bs=1024 \
	count=$((DTBS_SLOT / 1024)) iflag=fullblock status=none
dd if="${BINARIES_DIR}/dtbs.itb" of="$BOOTIMG" conv=notrunc status=none
cat "${BINARIES_DIR}/kernel.itb" >> "$BOOTIMG"
echo "post-image: boot.itb $(stat -c %s "$BOOTIMG") bytes"

fits "${BINARIES_DIR}/srgnboot.bin" "BROM image" $((128 * 1024))
fits "${BINARIES_DIR}/opensbi.itb" opensbi $((BOOT_OFF - OPENSBI_OFF))
fits "$BOOTIMG"                      boot  $((ROOTFS_OFF - BOOT_OFF))

rm -f "${BINARIES_DIR}/env.txt"

if [ -f "${BINARIES_DIR}/rootfs.ubi" ]; then
	fits "${BINARIES_DIR}/rootfs.ubi" rootfs $((DATA_OFF - ROOTFS_OFF))
else
	echo "post-image: no rootfs.ubi built" >&2
fi

rm -f "${BINARIES_DIR}/falcon-spl.bin" "${BINARIES_DIR}/u-boot-fel.bin" "${BINARIES_DIR}/u-boot.dtb" "${BINARIES_DIR}/sunxi-spl.bin"

# xfel's direct NAND commands address SPI0, while the physical NAND is on
# SPI1. Use the board's FEL-to-U-Boot/DFU path for both normal and full erase.
FLASHER_DIR="${BOARD_DIR}/../../../flasher"
mkdir -p "${BINARIES_DIR}/flasher"
for file in flash.py flash_esp.py ota.py bmc_ota.py ble_session.py esp_ota.py README.md; do
	need "${FLASHER_DIR}/${file}"
	cp "${FLASHER_DIR}/${file}" "${BINARIES_DIR}/flasher/${file}"
done
cp "${BOARD_DIR}/scripts/srgnlogo.py" "${BINARIES_DIR}/flasher/srgnlogo.py"
cp "${BOARD_DIR}/../../../flash.py" "${BINARIES_DIR}/flash.py"
# Remove obsolete generated copies so old entry points cannot diverge.
rm -f "${BINARIES_DIR}/flash_esp.py" "${BINARIES_DIR}/bmc_ota.py"
cat > "${BINARIES_DIR}/flash.sh" <<'EOF'
#!/bin/sh
set -eu
IMAGES_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "${IMAGES_DIR}/flasher/flash.py" --images "$IMAGES_DIR" "$@"
EOF
chmod +x "${BINARIES_DIR}/flash.sh"

cat > "${BINARIES_DIR}/flash-all.sh" <<'EOF'
#!/bin/sh
# Full-chip force erase and bad block rescan; destroys user data.
set -eu
IMAGES_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "${IMAGES_DIR}/flasher/flash.py" --images "$IMAGES_DIR" --scrub "$@"
EOF
chmod +x "${BINARIES_DIR}/flash-all.sh"

cat > "${BINARIES_DIR}/ota.sh" <<'EOF'
#!/bin/sh
set -eu
IMAGES_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "${IMAGES_DIR}/flasher/ota.py" --images "$IMAGES_DIR" "$@"
EOF
chmod +x "${BINARIES_DIR}/ota.sh"

python3 "${BOARD_DIR}/scripts/release-manifest.py" \
	--images "$BINARIES_DIR" --config "$BR2_CONFIG"
rm -f "$BINARIES_DIR/release-manifest.sig"
