#!/bin/sh
set -e

BOARD_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIR_IN="${BOARD_DIR}/devicetree/linux"
DIR_OUT="${BINARIES_DIR}/dt"

KDIR="${BUILD_DIR}/linux-${LINUX_VERSION_PROBED:-7.1.6}"
[ -d "$KDIR" ] || KDIR=$(echo "${BUILD_DIR}"/linux-*/ | head -1)

MKIMAGE="${HOST_DIR}/bin/mkimage"
DTC="${HOST_DIR}/bin/dtc"
[ -x "$DTC" ] || DTC=dtc

for old in base screen temp; do
	[ ! -d "${DIR_OUT}/$old" ] || rm -r -- "${DIR_OUT}/$old"
done
mkdir -p "${DIR_OUT}"
cpp -nostdinc \
	-I "${KDIR}/include" \
	-I "${KDIR}/arch/riscv/boot/dts" \
	-I "${KDIR}/arch/riscv/boot/dts/allwinner" \
	-I "${DIR_IN}/base" \
	-P -undef -x assembler-with-cpp \
	-o "${DIR_OUT}/srgncity.dts" "${DIR_IN}/base/devicetree-srgncity.dts"
"$DTC" -@ -q -I dts -O dtb -o "${DIR_OUT}/srgncity.dtb" "${DIR_OUT}/srgncity.dts"

cat > "${DIR_OUT}/dtbs.its" <<'EOF'
/dts-v1/;
/ {
	description = "ePass Next srgncity device tree";
	#address-cells = <1>;
	images {
		fdt-srgncity {
			description = "srgncity";
			data = /incbin/("./srgncity.dtb");
			type = "flat_dt";
			arch = "riscv";
			compression = "none";
			hash { algo = "crc32"; };
		};
	};
};
EOF
(cd "${DIR_OUT}" && "$MKIMAGE" -f dtbs.its "${BINARIES_DIR}/dtbs.itb" > /dev/null)
echo "mkdt: dtbs.itb $(stat -c %s "${BINARIES_DIR}/dtbs.itb") bytes"
