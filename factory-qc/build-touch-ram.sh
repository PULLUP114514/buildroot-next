#!/bin/sh
set -eu
br=$1
out=$2
src=$3
dest=$4
dir="$br/factory-qc"
cross="${HOST_DIR:-$out/host}/opt/wch-riscv-toolchain/bin/riscv-wch-elf-"
mkdir -p "$dest"
cd "$src"
"${cross}gcc" -march=rv32ec_zmmul_xw -mabi=ilp32e -msmall-data-limit=0 -msave-restore \
    -Os -ffunction-sections -fdata-sections -fno-common -nostartfiles -Wl,--gc-sections,--no-relax \
    -Wl,--wrap=TouchRegisters_WriteStart,--wrap=TouchRegisters_WriteByte,--wrap=TouchRegisters_WriteEnd \
    -Wl,--wrap=TouchRegisters_Abort,--wrap=TouchRegisters_Pending \
    --specs=nano.specs --specs=nosys.specs -T "$dir/touch-ram.ld" \
    -ICore -IUser -IPeripheral/inc -ITKYLIB -IDebug \
    Startup/startup_ch32v00X.S "$dir/touch-ram.c" User/touch_i2c.c User/touch_registers.c \
    User/system_ch32v00X.c Peripheral/src/ch32v00X_dbgmcu.c \
    Peripheral/src/ch32v00X_adc.c Peripheral/src/ch32v00X_gpio.c \
    Peripheral/src/ch32v00X_i2c.c Peripheral/src/ch32v00X_rcc.c Peripheral/src/ch32v00X_misc.c \
    TKYLIB/libCH32V00X_TOUCH.a -o "$dest/touch-ram.elf"
"${cross}objcopy" -O binary --gap-fill=0 "$dest/touch-ram.elf" "$dest/touch-ram.bin"
