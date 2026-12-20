#!/bin/sh
# Use one newly created /tmp/epass-mtp-XXXXXXXX directory per run.
set -eu
case "$(pwd -P)" in /tmp/epass-mtp-*) ;; *) exit 2 ;; esac
mkdir sd internal
mkdir sd/assets sd/app internal/assets internal/app internal/dispimg
for name in sd nosd; do
    sed -e "s|^storage \"/sd|storage \"$PWD/sd|;t" \
        -e "s|^storage \"/|storage \"$PWD/internal/|" \
        "volume-$name" > "umtprd_$name.conf"
done
cp umtprd_sd.conf umtprd.conf
if ! ./mtp-session >output 2>&1; then tail -n 36 output; exit 1; fi
grep '^PASS' output
grep -qx PASS output
