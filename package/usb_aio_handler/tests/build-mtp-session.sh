#!/bin/sh
# Build a host or target probe. No invocation of the gadget manager or mounting.
set -eu
src=$(cd "$1/src" && pwd)
mtp="$src/funcs/mtp"
tests=$(cd "$(dirname "$0")" && pwd)
cfg="$tests/../../../board/rhodesisland/epass-next/overlay/etc/umtprd"
dst=${2:?supply an empty output directory}
"${CC:-cc}" ${CFLAGS:-} -D_GNU_SOURCE -O1 -Wall -ffunction-sections \
    '-DMTP_SD_ROOT=getenv("TEST_SD_ROOT")' '-DMTP_CONF_DIR="."' \
    '-DMTP_MOUNTINFO="mountinfo"' -I"$src" -I"$mtp" "$tests/test-mtp-session.c" \
    "$src/aio_log.c" "$src/aio_util.c" "$mtp"/*.c "$mtp"/mtp_operations/*.c \
    -Wl,--gc-sections -Wl,--wrap=init_usb_mtp_gadget -Wl,--wrap=deinit_usb_mtp_gadget \
    -Wl,--wrap=handle_ffs_ep0 -pthread -o "$dst/mtp-session"
for name in sd nosd; do
    cp "$cfg/umtprd_$name.conf" "$dst/volume-$name"
done
cp "$tests/run-mtp-session.sh" "$dst/"
