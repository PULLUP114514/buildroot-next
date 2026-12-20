#!/bin/bash
# Run against an x86_64 kernel with nandsim, UBI, UBIFS and devtmpfs built in.
set -euo pipefail
kernel=$(realpath "${KERNEL_IMAGE:?set KERNEL_IMAGE to a test bzImage}")
here=$(cd "$(dirname "$0")" && pwd)
br=$(realpath "$here/../..")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p root/{proc,dev,sys,real,bin,tmp,lib64,lib/x86_64-linux-gnu,mnt,usr/share/epass,usr/sbin}
install -m755 "$here/grow-init" root/init
install -m755 "$here/grow-corrupt" root/bin/grow-corrupt
cc -Os -Wall -Werror -static "$here/grow-attrs.c" -o root/bin/grow-attrs
cp "$br/board/rhodesisland/epass-next/overlay/usr/sbin/epass-grow-data" root/usr/sbin/
cp "$br/output/target/usr/share/epass/grow.ubifs.gz" root/usr/share/epass/
for tool in busybox rsync ubiattach ubidetach ubimkvol ubirsvol ubirename ubiupdatevol ubirmvol; do
    cp -L "$(command -v "$tool")" root/bin/
done
for bin in root/bin/*; do
    (ldd "$bin" 2>/dev/null || :) | awk '/=> \// {print $3} $1 ~ /^\// {print $1}' |
        while read -r lib; do cp -L --parents "$lib" root; done
done
ln -s busybox root/bin/sh
mv root/bin/ubirename root/bin/ubirsvol root/usr/sbin/
(cd root && find . -print0 | cpio -o -0 -H newc --owner 0:0 --quiet | gzip -1 > ../ramfs.gz)
for geometry in "11 1734 680" "12 3782 1680" "12 3782 680"; do
    read -r power blocks original <<< "$geometry"
    timeout 90 qemu-system-x86_64 -machine q35,accel=kvm:tcg -m 768M -display none \
        -serial stdio -no-reboot -nodefaults -nic none -kernel "$kernel" -initrd ramfs.gz \
        -append "console=ttyS0 rdinit=/init loglevel=4 panic=1 ubi.fm_autoconvert=1 nandsim.id_bytes=0xec,0xda,0x10,0x95 nandsim.overridesize=$power nandsim.parts=$blocks original=$original" |
        tee guest.log
    grep -q DATA_GROW_PASSED guest.log
done
