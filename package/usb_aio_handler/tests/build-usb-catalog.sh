#!/bin/sh
# Build against the fully patched handler. Test paths stay in a temporary directory.
set -eu
src=$(cd "$1/src" && pwd)
epass="$src/funcs/epass"
tests=$(cd "$(dirname "$0")" && pwd)
out=${2:?supply an output file name}
"${CC:-cc}" ${CFLAGS:-} -D_GNU_SOURCE -Os -Wall -Wextra -ffunction-sections \
    '-DEPASS_PACKAGES_RUN="/proc/self/cwd"' -I"$src" -I"$epass" \
    "$tests/test-usb-catalog.c" "$epass/file_ops.c" "$epass/io_utils.c" \
    "$epass/protocol.c" "$epass/crc32.c" "$src/aio_util.c" \
    "$epass/shell_exec.c" "$epass/functionfs_descriptors.c" \
    -Wl,--gc-sections -o "$out"
